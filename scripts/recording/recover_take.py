"""Inspect an explicitly selected VoxGleam PCM24 checkpoint or copy its reviewed prefix."""
import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import re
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


def checked_prefix(path, state, rate, row, destination=None):
    channels, size, expected_hash = row
    require(state.st_size >= 44 + size, "short_complete_prefix")
    with open_checked(path, state) as src:
        stored = src.read(44)
        if stored == header(rate, channels, size):
            require(state.st_size == 44 + size + (size & 1), "finalized_extent_mismatch")
            if size & 1:
                src.seek(44 + size)
                require(src.read(1) == b"\0", "invalid_riff_padding")
                src.seek(44)
        else:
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
        checked_prefix(stage / name, state, rate, row)
        rows.append({"name": name, "channels": row[0], "checkpointBytes": row[1], "pcmSHA256": row[2],
                     "bytesPastCheckpoint": state.st_size - 44 - row[1]})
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


def recover(args):
    require(args.writer_stopped, "explicit_writer_stopped_confirmation_required")
    stage, report, states, stems = inspect(args.stage)
    require(re.fullmatch(SHA, args.confirm_review_sha256) and
            args.confirm_review_sha256 == report["reviewSHA256"], "review_not_confirmed_or_source_changed")
    require(args.output.name.endswith("-recovered"), "new_output_requires_recovered_suffix")
    parent = directory(args.output.parent)
    destination = parent / args.output.name
    require(destination != stage and stage not in destination.parents and destination not in stage.parents,
            "output_overlaps_source")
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
    completion = dict(report, status="recovered_partial_copy", sourceOverwritten=False)
    same_destination()
    pending = destination / MARKER_PENDING
    with pending.open("xb") as stream:
        stream.write((json.dumps(completion, sort_keys=True) + "\n").encode("ascii"))
        stream.flush()
        os.fsync(stream.fileno())
    # Publish only the local completion marker, after the entire copy has
    # been reviewed again. Hard-link creation cannot replace any existing file.
    same_destination()
    try:
        os.link(pending, destination / MARKER)
    except OSError:
        raise Refused("cannot_exclusively_finish_recovery_marker") from None
    pending.unlink()
    return completion


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="mode", required=True)
    first, second = sub.add_parser("inspect"), sub.add_parser("recover")
    for item in (first, second):
        item.add_argument("--stage", required=True, type=Path)
    second.add_argument("--output", required=True, type=Path)
    second.add_argument("--confirm-review-sha256", required=True)
    second.add_argument("--writer-stopped", action="store_true",
                        help="Operator has positively verified no recording writer can access the selected stage")
    args = parser.parse_args()
    try:
        result = inspect(args.stage)[1] if args.mode == "inspect" else recover(args)
        print(json.dumps(result, indent=2, sort_keys=True))
        return 0
    except (Refused, OSError, ValueError, RuntimeError) as error:
        reason = str(error) if isinstance(error, Refused) else "unreadable_or_invalid_take"
        print(json.dumps({"error": reason, "completeTake": False}), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
