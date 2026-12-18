"""Inspect or recover a VoxGleam PCM24 checkpoint, or verify a partial copy offline."""
import argparse
import errno
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import struct
import sys

OFFICIAL = "take.checkpoint"
PENDING = "take.checkpoint.pending"
MARKER = "RECOVERED-PARTIAL.json"
MARKER_PENDING = ".recovery-marker-pending"
IDENTITY = r"\.voxgleam-take-(?:0|[1-9][0-9]{0,19})-(?:0|[1-9][0-9]{0,19})"
NAME_WIDTHS = {"raw.wav": 1, "dry.wav": 1, "wet.wav": 2, "mix.wav": 2}
SHA = r"[0-9a-f]{64}"
MAX_RECORD = 8192
MAX_TOTAL = 2 * 1024**3
MAX_DATA = (1 << 32) - 37
CHUNK = 64 * 1024


class Refused(Exception):
    pass


def require(ok, reason):
    if not ok:
        raise Refused(reason)


def stat_plain(path, directory=False):
    s = path.lstat()
    require(not stat.S_ISLNK(s.st_mode)
            and not getattr(s, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT,
            "linked_entry")
    require((directory and stat.S_ISDIR(s.st_mode)) or
            (not directory and stat.S_ISREG(s.st_mode) and s.st_nlink == 1), "unexpected_entry_type")
    return s


def directory(path):
    require(".." not in path.parts, "noncanonical_path")
    value = path.absolute()
    require(not str(value).startswith(("//", "\\")), "remote_or_device_path_not_supported")
    for parent in reversed(value.parents):
        stat_plain(parent, directory=True)
    stat_plain(value, directory=True)
    return value


def key(s):
    return s.st_dev, s.st_ino, s.st_mode, s.st_size, s.st_mtime_ns, s.st_ctime_ns


def path_handle_key(s, *, windows):
    snapshot = key(s)
    if windows:
        # CPython's Windows pathname stat exposes creation as legacy ctime,
        # while fstat can expose FileBasicInfo.ChangeTime. Compare the
        # documented birth time only across those two metadata sources.
        return snapshot[:-1] + (getattr(s, "st_birthtime_ns", s.st_ctime_ns),)
    return snapshot


@contextmanager
def open_checked(path, s):
    flags = os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_NONBLOCK", 0)
    flags |= getattr(os, "O_BINARY", 0)
    fd = os.open(path, flags)
    with os.fdopen(fd, "rb") as stream:
        opened = os.fstat(fd)
        windows = os.name == "nt"
        require(stat.S_ISREG(opened.st_mode) and opened.st_nlink == 1
                and not getattr(opened, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
                and path_handle_key(opened, windows=windows) == path_handle_key(s, windows=windows),
                "source_changed")
        yield stream
        # Keep the full native handle-to-handle fingerprint, including
        # ChangeTime on Windows, across the actual byte read.
        require(key(os.fstat(fd)) == key(opened), "source_changed")


def fingerprint(path, s):
    require(key(stat_plain(path)) == key(s), "source_changed")


def read_record(path, s):
    require(0 < s.st_size <= MAX_RECORD, "invalid_checkpoint_extent")
    with open_checked(path, s) as stream:
        data = stream.read(MAX_RECORD + 1)
    require(len(data) == s.st_size, "source_changed")
    fingerprint(path, s)
    return data


def number(text):
    require(re.fullmatch(r"0|[1-9][0-9]{0,19}", text), "invalid_checkpoint_number")
    value = int(text)
    require(value < 1 << 64, "invalid_checkpoint_number")
    return value


def parse(record, stage_name):
    require(record.endswith(b"\n") and b"\r" not in record, "torn_checkpoint")
    rows = record.decode("ascii").split("\n")[:-1]
    require(7 <= len(rows) <= 10 and rows[0] == "VOXGLEAM_PCM24_CHECKPOINT_1", "invalid_checkpoint_schema")
    final = re.fullmatch(r"seal (" + SHA + r")", rows[-1])
    body = ("\n".join(rows[:-1]) + "\n").encode("ascii")
    require(final and hashlib.sha256(body).hexdigest() == final[1], "checkpoint_seal_mismatch")
    require(rows[1] == "id " + stage_name and re.fullmatch(IDENTITY, stage_name),
            "stage_identity_mismatch")
    require(rows[2] in ("rate 44100", "rate 48000") and rows[3].startswith("first ")
            and rows[4].startswith("frames "), "invalid_checkpoint_format")
    rate, first, frames = int(rows[2][5:]), number(rows[3][6:]), number(rows[4][7:])
    require(0 < frames < (1 << 64) - first, "invalid_checkpoint_frame_range")
    stems = {}
    for row in rows[5:-1]:
        fields = row.split(" ")
        require(len(fields) == 5 and fields[0] == "stem", "invalid_checkpoint_stem")
        _, name, channels, extent, digest = fields
        require(name in NAME_WIDTHS and name not in stems and channels == str(NAME_WIDTHS[name])
                and re.fullmatch(SHA, digest), "invalid_checkpoint_stem")
        size = number(extent)
        require(size == frames * NAME_WIDTHS[name] * 3 and size <= MAX_DATA,
                "inconsistent_complete_prefix")
        stems[name] = (int(channels), size, digest)
    require(list(stems) == [name for name in NAME_WIDTHS if name in stems], "invalid_checkpoint_stem_order")
    return rate, first, frames, stems


def header(rate, channels, size):
    return struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + size + (size & 1),
                       b"WAVE", b"fmt ", 16, 1, channels, rate, rate * channels * 3,
                       channels * 3, 24, b"data", size)


def checked_prefix(path, state, rate, row, destination=None, *, finalized=False):
    channels, size, expected_hash = row
    require(state.st_size >= 44 + size, "short_complete_prefix")
    with open_checked(path, state) as src:
        stored = src.read(44)
        finalized_header = stored == header(rate, channels, size)
        if finalized_header:
            require(state.st_size == 44 + size + (size & 1), "finalized_extent_mismatch")
            if size & 1:
                src.seek(44 + size)
                require(src.read(1) == b"\0", "invalid_riff_padding")
                src.seek(44)
        else:
            require(not finalized, "expected_final_pcm24_header")
            require(stored == header(rate, channels, 0), "not_writer_pcm24_header")
        if destination is not None:
            destination.write(header(rate, channels, size))
        digest, remaining = hashlib.sha256(), size
        while remaining:
            data = src.read(min(remaining, CHUNK))
            require(bool(data), "short_complete_prefix")
            digest.update(data)
            if destination is not None:
                destination.write(data)
            remaining -= len(data)
        require(digest.hexdigest() == expected_hash, "prefix_digest_mismatch")
        if destination is not None and size & 1:
            destination.write(b"\0")
    fingerprint(path, state)
    # A finalized odd-length payload has one mandatory RIFF padding byte.
    # Only bytes beyond the active (placeholder-header) payload are unsealed.
    return 0 if finalized_header else state.st_size - 44 - size


def inventory(stage):
    names = set()
    with os.scandir(stage) as children:
        for child in children:
            require(len(names) < len(NAME_WIDTHS) + 2, "too_many_stage_entries")
            names.add(child.name)
    return names


def inspect(stage):
    stage = directory(stage)
    require(re.fullmatch(IDENTITY, stage.name), "not_a_voxgleam_take_stage")
    stage_state = stat_plain(stage, directory=True)
    entries = inventory(stage)
    require(OFFICIAL in entries, "no_complete_checkpoint")
    record_state = stat_plain(stage / OFFICIAL)
    record = read_record(stage / OFFICIAL, record_state)
    rate, first, frames, stems = parse(record, stage.name)
    expected = {OFFICIAL, *stems}
    require(entries == expected or entries == expected | {PENDING}, "unexpected_or_missing_stage_entries")
    observations = {OFFICIAL: record_state}
    if PENDING in entries:
        pending = observations[PENDING] = stat_plain(stage / PENDING)
        # An interrupted later write never displaces the sealed authoritative
        # marker. Never parse or copy even a valid-looking pending record.
        require(pending.st_size <= MAX_RECORD, "invalid_pending_extent")
    for name in stems:
        observations[name] = stat_plain(stage / name)
    require(sum(s.st_size for s in observations.values()) <= MAX_TOTAL, "recovery_budget_exceeded")
    rows = []
    for name, row in stems.items():
        state = observations[name]
        unsealed = checked_prefix(stage / name, state, rate, row)
        rows.append({"name": name, "channels": row[0], "checkpointBytes": row[1], "pcmSHA256": row[2],
                     "bytesPastCheckpoint": unsealed})
    for name, s in observations.items():
        fingerprint(stage / name, s)
    require(inventory(stage) == entries
            and key(stat_plain(directory(stage), directory=True)) == key(stage_state), "source_inventory_changed")
    result = {
        "schema": 1, "takeStage": stage.name, "status": "partial_copy_eligible", "completeTake": False,
        "rate": rate, "firstFrame": first, "checkpointFrames": frames, "bits": 24,
        "checkpointSHA256": hashlib.sha256(record).hexdigest(), "ignoredPendingCheckpoint": PENDING in entries,
        "stems": rows,
    }
    # Bind this review to the same observed files/lengths, not only their
    # validated prefixes. Do not expose machine paths or inode identifiers.
    bound = json.dumps([result, {name: key(s) for name, s in observations.items()}],
                       sort_keys=True, separators=(",", ":")).encode("ascii")
    result["reviewSHA256"] = hashlib.sha256(bound).hexdigest()
    return stage, result, observations, stems


def recovery_destination(stage, output):
    require(output.name.endswith("-recovered"), "new_output_requires_recovered_suffix")
    destination = directory(output.parent) / output.name
    require(destination != stage and stage not in destination.parents and destination not in stage.parents,
            "output_overlaps_source")
    try:
        destination.lstat()
    except FileNotFoundError:
        return destination
    raise Refused("recovery_output_already_exists")


def marker_bytes(completion):
    return (json.dumps(completion, sort_keys=True) + "\n").encode("ascii")


def recovery_bytes(completion):
    """Logical file sizes only; allocation overhead and free space can change."""
    audio = sum(44 + row["checkpointBytes"] + (row["checkpointBytes"] & 1)
                for row in completion["stems"])
    return audio + len(marker_bytes(completion))


def check_space(parent, needed):
    try:
        free = shutil.disk_usage(parent).free
    except OSError:
        # Capacity cannot be queried on every supported volume. Ordinary
        # write/fsync errors still fail closed; never treat this as a reservation.
        return
    require(free >= needed, "insufficient_recovery_space")


def storage_full(error):
    return isinstance(error, OSError) and (
        error.errno == errno.ENOSPC or
        (hasattr(errno, "EDQUOT") and error.errno == errno.EDQUOT) or
        getattr(error, "winerror", None) in (39, 112))


def parse_marker(data):
    # Only the exact v1 writer format is accepted, including key uniqueness.
    # Rebuild its sealed checkpoint, reusing the original name/width/order,
    # frame interval and RIFF limits before interpreting any stem as a path.
    bad = "invalid_recovery_marker"
    try:
        entry = json.loads(data.decode("ascii"))
    except (ValueError, RecursionError):
        raise Refused(bad) from None
    fields = {"schema", "takeStage", "status", "completeTake", "sourceOverwritten",
              "rate", "bits", "firstFrame", "checkpointFrames", "stems",
              "checkpointSHA256", "reviewSHA256", "ignoredPendingCheckpoint"}
    require(isinstance(entry, dict) and set(entry) == fields and marker_bytes(entry) == data, bad)
    require(all(type(entry[k]) is int for k in ("schema", "rate", "bits", "firstFrame", "checkpointFrames"))
            and entry["schema"] == 1 and entry["bits"] == 24
            and entry["status"] == "recovered_partial_copy" and entry["completeTake"] is False
            and entry["sourceOverwritten"] is False and type(entry["ignoredPendingCheckpoint"]) is bool
            and isinstance(entry["takeStage"], str) and re.fullmatch(IDENTITY, entry["takeStage"])
            and isinstance(entry["reviewSHA256"], str) and re.fullmatch(SHA, entry["reviewSHA256"])
            and isinstance(entry["stems"], list) and 1 <= len(entry["stems"]) <= len(NAME_WIDTHS), bad)
    body = (f"VOXGLEAM_PCM24_CHECKPOINT_1\nid {entry['takeStage']}\nrate {entry['rate']}\n"
            f"first {entry['firstFrame']}\nframes {entry['checkpointFrames']}\n")
    for row in entry["stems"]:
        require(isinstance(row, dict) and set(row) == {"name", "channels", "checkpointBytes",
                                                        "pcmSHA256", "bytesPastCheckpoint"}
                and isinstance(row["name"], str) and row["name"] in NAME_WIDTHS
                and type(row["channels"]) is int and type(row["checkpointBytes"]) is int
                and isinstance(row["pcmSHA256"], str) and re.fullmatch(SHA, row["pcmSHA256"])
                and type(row["bytesPastCheckpoint"]) is int and 0 <= row["bytesPastCheckpoint"] <= MAX_TOTAL, bad)
        body += f"stem {row['name']} {row['channels']} {row['checkpointBytes']} {row['pcmSHA256']}\n"
    encoded = body.encode("ascii")
    record = encoded + f"seal {hashlib.sha256(encoded).hexdigest()}\n".encode("ascii")
    checkpoint_sha256 = hashlib.sha256(record).hexdigest()
    require(checkpoint_sha256 == entry["checkpointSHA256"], bad)
    return parse(record, entry["takeStage"]), checkpoint_sha256


def verify_copy(output, *, pending=None, expected_checkpoint=None):
    if expected_checkpoint is not None:
        require(re.fullmatch(SHA, expected_checkpoint), "invalid_expected_checkpoint_sha256")
    target = directory(output)
    initial = stat_plain(target, directory=True)
    marker = MARKER if pending is None else MARKER_PENDING
    entries = inventory(target)
    require(marker in entries, "missing_recovery_marker")
    states = {marker: stat_plain(target / marker)}
    data = read_record(target / marker, states[marker])
    if pending is not None:
        require(data == marker_bytes(pending), "written_marker_mismatch")
    (rate, first, frames, stems), checkpoint_sha256 = parse_marker(data)
    if expected_checkpoint is not None:
        require(checkpoint_sha256 == expected_checkpoint, "unexpected_recovery_checkpoint")
    require(entries == {marker, *stems}, "unexpected_or_missing_copy_entries")
    require(sum(row[1] for row in stems.values()) <= MAX_TOTAL, "recovery_budget_exceeded")
    for name, row in stems.items():
        states[name] = stat_plain(target / name)
        checked_prefix(target / name, states[name], rate, row, finalized=True)
    for name, state in states.items():
        fingerprint(target / name, state)
    require(entries == inventory(target) and key(initial) == key(stat_plain(directory(target), directory=True)),
            "copy_inventory_changed")
    result = {"schema": 1, "status": "verified_partial_copy", "completeTake": False, "bits": 24,
              "rate": rate, "firstFrame": first, "checkpointFrames": frames, "stems": list(stems)}
    if expected_checkpoint is not None:
        result["matchedCheckpointSHA256"] = checkpoint_sha256
    return result


def recover(args):
    require(args.writer_stopped, "explicit_writer_stopped_confirmation_required")
    stage, report, states, stems = inspect(args.stage)
    require(re.fullmatch(SHA, args.confirm_review_sha256) and
            args.confirm_review_sha256 == report["reviewSHA256"], "review_not_confirmed_or_source_changed")
    destination = recovery_destination(stage, args.output)
    completion = dict(report, status="recovered_partial_copy", sourceOverwritten=False)
    check_space(destination.parent, recovery_bytes(completion))
    try:
        destination.mkdir(mode=0o700)  # Exclusive even for an existing empty directory.
    except FileExistsError:
        raise Refused("recovery_output_already_exists") from None
    opened = stat_plain(destination, directory=True)
    def same_destination():
        actual = stat_plain(directory(destination), directory=True)
        require((actual.st_dev, actual.st_ino) == (opened.st_dev, opened.st_ino), "output_replaced")
    # Only the final marker denotes a usable result. On error the newly made,
    # incomplete directory is left for the operator. Never delete or replace.
    for name, row in stems.items():
        directory(stage)
        same_destination()
        with (destination / name).open("xb") as stream:
            checked_prefix(stage / name, states[name], report["rate"], row, stream)
            stream.flush()
            os.fsync(stream.fileno())
    _, now, _, _ = inspect(args.stage)
    require(now["reviewSHA256"] == report["reviewSHA256"], "source_changed_during_copy")
    same_destination()
    pending = destination / MARKER_PENDING
    with pending.open("xb") as stream:
        stream.write(marker_bytes(completion))
        stream.flush()
        os.fsync(stream.fileno())
    # Source verification alone cannot establish what was written. Read back
    # all finalized stems against this exact pending marker before publication.
    same_destination()
    try:
        verify_copy(destination, pending=completion)
    except (Refused, OSError, ValueError, RuntimeError) as error:
        raise Refused("recovered_copy_readback_failed") from error
    # Read-back can be lengthy. Do not commit if the supposedly stopped
    # writer resumed during it, even if it only added an unreviewed tail.
    require(inventory(directory(stage)) == set(states)
            and all(key(stat_plain(stage / name)) == key(s) for name, s in states.items()),
            "source_changed_during_copy")
    same_destination()
    try:
        os.link(pending, destination / MARKER)
    except OSError as error:
        if storage_full(error):
            raise
        raise Refused("cannot_exclusively_finish_recovery_marker") from None
    pending.unlink()
    return completion


GUIDE_ERRORS = {
    "interactive_terminal_required": "引导模式需要可查看预览并手动输入的终端。管道或重定向不会触发导出。",
    "recovery_path_required": "必须明确填写目录；没有选择默认目录。",
    "not_a_voxgleam_take_stage": "请选择原命名的 VoxGleam 中断目录（.voxgleam-take-…）。普通 WAV 和正式录音目录不适用。",
    "no_complete_checkpoint": "没有已完成的检查点，不能推算或拼接恢复。",
    "new_output_requires_recovered_suffix": "目标名称必须以 -recovered 结尾。",
    "recovery_output_already_exists": "这个目标已存在，不会覆盖。请选另一个新目录名。",
    "output_overlaps_source": "请选择中断目录之外的目标，不要写在源目录里。",
    "review_not_confirmed_or_source_changed": "源在预览后发生变化，已拒绝导出。停写并冻结后重新查看。",
    "source_changed_during_copy": "复制期间源发生变化，未完成恢复。",
    "recovered_copy_readback_failed": "目标副本读回复核失败，未生成完成标记。保留原目录，另选新目标重试。",
    "insufficient_recovery_space": "目标可用空间小于副本文件大小，尚未创建目标目录。请释放空间或另选磁盘。",
    "recovery_storage_full": "目标磁盘空间或配额不足，没有完成恢复。请保留原件，腾出空间后另选新目录。",
    "linked_entry": "请选择实际本地路径；恢复不跟随链接或系统路径别名。",
    "unreadable_or_invalid_take": "无法读取或写入所选位置。检查目录和权限后重试。",
    "recovery_permission_denied": "所选位置没有所需的读写权限。请保留源目录，另选可写的新目标。",
}
TRACK_LABEL = {"raw.wav": "原始干声", "dry.wav": "对齐干声", "wet.wav": "湿声", "mix.wav": "混音"}
GUIDE_CONFIRM = "EXPORT"


def chosen_path(value, prompt):
    raw = input(prompt) if value is None else value
    require(raw.strip(), "recovery_path_required")
    return Path(raw)


def guided(args):
    require(sys.stdin.isatty() and sys.stdout.isatty(), "interactive_terminal_required")
    print("VoxGleam · 中断录音恢复（离线）")
    print("仅限已停止且保留正式检查点的中断录音。不查找目录，也不修复普通 WAV。")
    try:
        requested = chosen_path(args.stage, "中断目录路径（保留 .voxgleam-take-… 原名）：")
        print("正在只读校验所选目录…", flush=True)
        stage, report, _, _ = inspect(requested)
        output = chosen_path(args.output, "新目标目录路径（以 -recovered 结尾、父目录已存在）：")
        destination = recovery_destination(stage, output)
        rate, first, frames = report["rate"], report["firstFrame"], report["checkpointFrames"]
        seconds, micros = divmod(frames * 1000000 // rate, 1000000)
        print(f"来源：{str(stage)!r}\n另存到：{str(destination)!r}")
        print(f"可恢复时长：{seconds}.{micros:06d} 秒 · {frames} 帧 · {rate} Hz · {report['bits']}-bit PCM")
        print(f"覆盖源帧 [{first}, {first + frames})，不包含结束帧；将另存以下音轨：")
        for stem in report["stems"]:
            name = stem["name"]
            channels = "单声道" if stem["channels"] == 1 else "立体声"
            tail = stem["bytesPastCheckpoint"]
            detail = f" · 将忽略 {tail} 个未校验尾部字节" if tail else ""
            print(f"  {name} · {TRACK_LABEL[name]} · {channels}{detail}")
        completion = dict(report, status="recovered_partial_copy", sourceOverwritten=False)
        print(f"副本文件大小：{recovery_bytes(completion)} 字节（WAV 与清单，不含文件系统开销）。")
        if report["ignoredPendingCheckpoint"]:
            print("未提交的检查点已忽略。")
        print("仅恢复部分副本：不包含正式检查点之后的录音，不代表完整。不会修改源或覆盖目标。")
        print("只有在你已确认录音和写入完全停止、同意另存上述部分副本时，才输入 EXPORT。")
        if input("确认 [EXPORT；回车或其他输入取消]：") != GUIDE_CONFIRM:
            print("已取消，未创建副本。")
            return 0
    except (EOFError, KeyboardInterrupt):
        print("\n已取消，未创建副本。")
        return 0

    # Only the real terminal confirmation grants the existing recover call
    # its stop attestation and the exact read-only review digest. It rechecks
    # the stage/destination; changes while awaiting consent do not export.
    try:
        completed = recover(argparse.Namespace(stage=stage, output=destination,
                            writer_stopped=True, confirm_review_sha256=report["reviewSHA256"]))
    except KeyboardInterrupt:
        print("\n导出已中断。没有 RECOVERED-PARTIAL.json 的目标不算恢复成功。", file=sys.stderr)
        return 1
    except (Refused, OSError, ValueError, RuntimeError):
        print("没有 RECOVERED-PARTIAL.json 的目标不算恢复成功；不会自动清理。", file=sys.stderr)
        raise
    require(completed["status"] == "recovered_partial_copy", "unreadable_or_invalid_take")
    print(f"已另存部分副本：{str(destination)!r}。请保留 {MARKER}。")
    print(f"请单独保存源检查点指纹，供今后核对副本：checkpointSHA256={report['checkpointSHA256']}")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="mode", required=True)
    first, second = sub.add_parser("inspect"), sub.add_parser("recover")
    for item in (first, second):
        item.add_argument("--stage", required=True, type=Path)
    guide = sub.add_parser("guided", help="交互式查看与另存中断录音的部分副本")
    verify = sub.add_parser("verify", help="只读核对部分副本的清单、WAV 格式和逐轨 PCM 摘要")
    verify.add_argument("--output", required=True, help="包含 RECOVERED-PARTIAL.json 的副本目录")
    verify.add_argument("--expect-checkpoint-sha256", metavar="HEX",
                        help="与此前 inspect 独立保留的 checkpointSHA256 匹配；仍逐轨复核 PCM")
    guide.add_argument("--stage", help="已停止的中断目录；不填则手动输入")
    guide.add_argument("--output", help="新目录，名称以 -recovered 结尾；不填则手动输入")
    second.add_argument("--output", required=True, type=Path)
    second.add_argument("--confirm-review-sha256", required=True)
    second.add_argument("--writer-stopped", action="store_true",
                        help="Operator has positively verified no recording writer can access the selected stage")
    args = parser.parse_args()
    try:
        if args.mode == "guided":
            return guided(args)
        if args.mode == "verify":
            result = verify_copy(chosen_path(args.output, ""),
                                 expected_checkpoint=args.expect_checkpoint_sha256)
        else:
            result = inspect(args.stage)[1] if args.mode == "inspect" else recover(args)
        print(json.dumps(result, indent=2, sort_keys=True))
        return 0
    except (Refused, OSError, ValueError, RuntimeError) as error:
        reason = str(error) if isinstance(error, Refused) else "unreadable_or_invalid_take"
        if storage_full(error):
            reason = "recovery_storage_full"
        if args.mode == "guided":
            if isinstance(error, PermissionError):
                reason = "recovery_permission_denied"
            message = GUIDE_ERRORS.get(reason, "所选中断目录未通过安全校验，没有完成恢复。")
            print(f"{message} [{reason}]", file=sys.stderr)
        else:
            print(json.dumps({"error": reason, "completeTake": False}), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
