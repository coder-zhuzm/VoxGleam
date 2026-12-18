"""CLI recovery against interrupted temporary snapshots of synthetic PCM24."""
from contextlib import contextmanager, redirect_stderr
from io import StringIO
import errno
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import struct
import subprocess
from time import monotonic
import sys
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
CLI = ROOT / "scripts/recording/recover_take.py"
W = {"raw.wav": 1, "dry.wav": 1, "wet.wav": 2, "mix.wav": 2}
FILE = "take.checkpoint"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def pcm24(values):
    return b"".join(value.to_bytes(3, "little", signed=True) for value in values)


def header(rate, width, count):
    size = count * width * 3
    return struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + size + (size & 1), b"WAVE", b"fmt ",
                       16, 1, width, rate, 3 * width * rate, 3 * width, 24, b"data", size)


class Recovery(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="private-vox-take-")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve(strict=True)
        self.stage = self.root / ".voxgleam-take-13-27"
        self.stage.mkdir()
        self.rate, self.frames, self.first = 44100, 5, 739
        self.payload = {
            "raw.wav": pcm24([0, 2, -11, 65433, -82242]),
            "dry.wav": pcm24([1, 2, 3, 4, 5]),
            "wet.wav": pcm24([-1, 1] * self.frames),
            "mix.wav": pcm24([7, -17] * self.frames),
        }
        self.records = {name: (width, self.payload[name]) for name, width in W.items()}
        self.official()
        for name, (width, body) in self.records.items():
            (self.stage / name).write_bytes(header(self.rate, width, 0) + body)
        self.output = self.root / "explicit-recovered"

    def official(self):
        body = (f"VOXGLEAM_PCM24_CHECKPOINT_1\nid {self.stage.name}\nrate {self.rate}\n"
                f"first {self.first}\nframes {self.frames}\n")
        for name, (width, payload) in self.records.items():
            body += f"stem {name} {width} {len(payload)} {sha(payload)}\n"
        value = body.encode("ascii")
        (self.stage / FILE).write_bytes(value + f"seal {sha(value)}\n".encode("ascii"))

    def invoke(self, mode="inspect", *args, error=None):
        target = ["--output", str(self.output)] if mode == "verify" else ["--stage", str(self.stage)]
        command = [sys.executable, "-B", str(CLI), mode, *target, *args]
        p = subprocess.run(command, cwd=self.root, capture_output=True, encoding="utf-8", timeout=20)
        self.assertEqual(p.returncode, 1 if error else 0, p.stderr or p.stdout)
        self.assertFalse(p.stdout if error else p.stderr)
        self.assertNotIn("private-vox-take-", p.stdout + p.stderr)
        record = json.loads(p.stderr if error else p.stdout)
        self.assertIs(record["completeTake"], False)
        if error:
            self.assertEqual(record["error"], error)
        return record

    def recover(self, review, *, yes=True, error=None):
        args = ["--output", str(self.output), "--confirm-review-sha256", review]
        if yes:
            args.append("--writer-stopped")
        return self.invoke("recover", *args, error=error)

    def contents(self):
        return {path.name: path.read_bytes() for path in self.stage.iterdir()}

    def check_output(self):
        for name, (width, payload) in self.records.items():
            expected = header(self.rate, width, self.frames) + payload + b"\0" * (len(payload)&1)
            self.assertEqual((self.output / name).read_bytes(), expected)
        saved = json.loads((self.output / "RECOVERED-PARTIAL.json").read_bytes())
        self.assertEqual(saved["status"], "recovered_partial_copy")
        self.assertIs(saved["completeTake"], False)
        self.assertEqual({p.name for p in self.output.iterdir()}, set(self.records) | {"RECOVERED-PARTIAL.json"})
        checked = self.invoke("verify")
        self.assertEqual(checked, {"schema": 1, "status": "verified_partial_copy", "completeTake": False,
                                   "rate": self.rate, "firstFrame": self.first, "bits": 24,
                                   "checkpointFrames": self.frames, "stems": list(self.records)})

    @staticmethod
    def recovery_module():
        spec = importlib.util.spec_from_file_location("recover_take", CLI)
        tool = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(tool)
        return tool

    def test_checkpoint_padding_is_not_audio_tail(self):
        # The writer may have closed one stem before interruption. An equally
        # long zero suffix on a still-open stem is *not* known to be padding.
        raw = self.stage / "raw.wav"
        raw.write_bytes(header(self.rate, 1, self.frames) + self.payload["raw.wav"] + b"\0")
        with (self.stage / "dry.wav").open("ab") as dry:
            dry.write(b"\0")
        before = self.contents()
        review = self.invoke()
        self.assertEqual([row["bytesPastCheckpoint"] for row in review["stems"]], [0, 1, 0, 0])
        completed = self.recover(review["reviewSHA256"])
        self.assertEqual(completed["stems"], review["stems"])
        self.check_output()
        self.assertEqual(self.contents(), before)

    def test_space_check_precedes_directory_and_counts_exact_logical_files(self):
        tool = self.recovery_module()
        before = self.contents()
        review = self.invoke()
        args = SimpleNamespace(stage=self.stage, output=self.output, writer_stopped=True,
                               confirm_review_sha256=review["reviewSHA256"])
        # Compute the threshold independently from fixture payloads (including
        # odd RIFF pad bytes) and the documented completion marker.
        complete = dict(review, status="recovered_partial_copy", sourceOverwritten=False)
        size = sum(44 + len(body) + (len(body) & 1) for _, body in self.records.values())
        size += len((json.dumps(complete, sort_keys=True) + "\n").encode("ascii"))
        with patch("shutil.disk_usage", return_value=SimpleNamespace(free=size - 1)) as usage:
            with self.assertRaisesRegex(tool.Refused, "^insufficient_recovery_space$"):
                tool.recover(args)
            usage.assert_called_once_with(self.output.parent)
        self.assertFalse(self.output.exists())
        with patch("shutil.disk_usage", return_value=SimpleNamespace(free=size)):
            tool.recover(args)
        self.assertEqual(size, sum(p.stat().st_size for p in self.output.iterdir()))
        self.check_output()
        self.assertEqual(self.contents(), before)

    def test_unavailable_estimate_and_midwrite_full_disk_never_publish(self):
        tool = self.recovery_module()
        before = self.contents()
        commands = [str(CLI), "recover", "--stage", str(self.stage), "--output", str(self.output),
                    "--confirm-review-sha256", self.invoke()["reviewSHA256"], "--writer-stopped"]
        err = StringIO()
        with patch.object(sys, "argv", commands), redirect_stderr(err), \
                patch("shutil.disk_usage", side_effect=OSError("unknown capacity")), \
                patch.object(tool.os, "fsync", side_effect=OSError(errno.ENOSPC, "disk full")):
            self.assertEqual(tool.main(), 1)
        self.assertEqual(json.loads(err.getvalue()), {"error": "recovery_storage_full", "completeTake": False})
        self.assertTrue(self.output.is_dir())
        self.assertFalse((self.output / "RECOVERED-PARTIAL.json").exists())
        self.invoke("verify", error="missing_recovery_marker")
        self.assertEqual(self.contents(), before)

    def test_guided_preview_distinguishes_unsealed_tail_and_padding(self):
        (self.stage / "raw.wav").write_bytes(header(self.rate, 1, self.frames) + self.payload["raw.wav"] + b"\0")
        with (self.stage / "wet.wav").open("ab") as wet:
            wet.write(b"\0\0")
        before = self.contents()
        with self.terminal() as (see, enter, finish):
            preview = see("确认 [EXPORT")
            self.assertIn("wet.wav · 湿声 · 立体声 · 将忽略 2 个未校验尾部字节", preview)
            self.assertNotIn("raw.wav · 原始干声 · 单声道 · 将忽略", preview)
            self.assertIn("副本文件大小：", preview)
            enter("")
            self.assertIn("已取消", finish())
        self.assertFalse(self.output.exists())
        self.assertEqual(self.contents(), before)

    def test_readback_catches_damage_after_writing_and_withholds_marker(self):
        tool = self.recovery_module()
        original = self.contents()
        review = self.invoke()["reviewSHA256"]
        inspect = tool.inspect

        def damage_written_pcm(stage):
            result = inspect(stage)
            if self.output.exists():  # second source check; the WAVs are closed
                raw = self.output / "raw.wav"
                data = bytearray(raw.read_bytes())
                data[44] ^= 1
                raw.write_bytes(data)
            return result

        args = SimpleNamespace(stage=self.stage, output=self.output, writer_stopped=True,
                               confirm_review_sha256=review)
        with patch.object(tool, "inspect", side_effect=damage_written_pcm):
            with self.assertRaisesRegex(tool.Refused, "recovered_copy_readback_failed"):
                tool.recover(args)
        self.assertEqual(self.contents(), original)
        self.assertFalse((self.output / "RECOVERED-PARTIAL.json").exists())
        self.invoke("verify", error="missing_recovery_marker")

    def test_source_resuming_during_readback_withholds_marker(self):
        tool = self.recovery_module()
        verify = tool.verify_copy

        def append_tail(*args, **kwargs):
            result = verify(*args, **kwargs)
            with (self.stage / "dry.wav").open("ab") as out:
                out.write(b"late tail")
            return result

        args = SimpleNamespace(stage=self.stage, output=self.output, writer_stopped=True,
                               confirm_review_sha256=self.invoke()["reviewSHA256"])
        with patch.object(tool, "verify_copy", side_effect=append_tail):
            with self.assertRaisesRegex(tool.Refused, "source_changed_during_copy"):
                tool.recover(args)
        self.assertFalse((self.output / "RECOVERED-PARTIAL.json").exists())

    def test_verify_moved_subset_without_stage_and_reject_corruption(self):
        self.rate = 48000
        self.records = {"raw.wav": self.records["raw.wav"]}
        for name in ("dry.wav", "wet.wav", "mix.wav"):
            (self.stage / name).unlink()
        self.official()
        (self.stage / "raw.wav").write_bytes(header(self.rate, 1, 0) + self.payload["raw.wav"])
        self.recover(self.invoke()["reviewSHA256"])
        self.stage.rename(self.root / "offline")
        self.output = self.output.rename(self.root / "复核 moved")
        self.check_output()
        path = self.output / "raw.wav"
        good = path.read_bytes()
        for broken, reason in (
                (header(self.rate, 1, 0) + good[44:], "expected_final_pcm24_header"),
                (good[:-1] + b"x", "invalid_riff_padding"),
                (good + b"x", "finalized_extent_mismatch"),
                (good[:44] + b"x" + good[45:], "prefix_digest_mismatch")):
            path.write_bytes(broken)
            self.invoke("verify", error=reason)
            self.assertEqual(path.read_bytes(), broken)
        path.write_bytes(good)
        (self.output / "extra.txt").write_bytes(b"unchanged")
        self.invoke("verify", error="unexpected_or_missing_copy_entries")

    def test_verify_requires_original_marker_shape_and_exact_stems(self):
        self.recover(self.invoke()["reviewSHA256"])
        marker = self.output / "RECOVERED-PARTIAL.json"
        good = marker.read_bytes()
        for broken in (b"{", good.replace(b'"schema": 1', b'"schema": 1, "schema": 1'),
                       good.replace(b'"completeTake": false', b'"completeTake": true'),
                       good.replace(b'"channels": 1', b'"channels": true'),
                       good.replace(b'"firstFrame": 739', b'"firstFrame": 738'),
                       good.replace(b'"raw.wav"', b'"../unlisted.wav"')):
            marker.write_bytes(broken)
            self.invoke("verify", error="invalid_recovery_marker")
            self.assertEqual(marker.read_bytes(), broken)
        marker.write_bytes(good)
        (self.output / "mix.wav").unlink()
        self.invoke("verify", error="unexpected_or_missing_copy_entries")

    @unittest.skipUnless(os.name == "posix", "requires symlink permission")
    def test_verify_refuses_linked_outputs(self):
        self.recover(self.invoke()["reviewSHA256"])
        path = self.output / "raw.wav"
        saved = path.rename(self.root / "elsewhere")
        path.symlink_to(saved)
        self.invoke("verify", error="linked_entry")
        path.unlink()
        os.link(saved, path)
        self.invoke("verify", error="unexpected_entry_type")

    def test_explicit_copy_ignores_unverified_tails_and_pending_record(self):
        (self.stage / "take.checkpoint.pending").write_bytes(b"unsealed-torn-write")
        for name, tail in (("raw.wav", b"xyz!"), ("wet.wav", b"ab"), ("mix.wav", b"\xff"*6)):
            path = self.stage / name
            path.write_bytes(path.read_bytes() + tail)
        old = self.contents()
        info = self.invoke()
        self.assertFalse(self.output.exists())
        self.assertTrue(info["ignoredPendingCheckpoint"])
        self.assertEqual(info["checkpointFrames"], self.frames)
        self.assertEqual([s["bytesPastCheckpoint"] for s in info["stems"]], [4, 0, 2, 6])
        self.recover(info["reviewSHA256"], yes=False, error="explicit_writer_stopped_confirmation_required")
        self.assertFalse(self.output.exists())
        self.recover(info["reviewSHA256"], error=None)
        self.check_output()
        self.assertEqual(self.contents(), old)

    def test_torn_sealed_or_renamed_identity_is_not_inferred(self):
        file = self.stage / FILE
        good = file.read_bytes()
        (self.stage / "take.checkpoint.pending").write_bytes(good)
        file.write_bytes(good[:-7])
        self.invoke(error="torn_checkpoint")
        file.write_bytes(good.replace(b"first 739", b"first 740"))
        self.invoke(error="checkpoint_seal_mismatch")
        file.write_bytes(good)
        new = self.stage.with_name(".voxgleam-take-14-29")
        self.stage.rename(new)
        self.stage = new
        self.invoke(error="stage_identity_mismatch")

    def test_inconsistent_prefix_hash_and_undisclosed_files(self):
        path = self.stage / "dry.wav"
        good = path.read_bytes()
        path.write_bytes(good[:-1])
        self.invoke(error="short_complete_prefix")
        path.write_bytes(good[:-1] + b"x")
        self.invoke(error="prefix_digest_mismatch")
        path.write_bytes(good)
        (self.stage / "sidecar.txt").write_bytes(b"never copy")
        self.invoke(error="unexpected_or_missing_stage_entries")

    def test_partial_final_header_commit_and_stale_review(self):
        raw = self.stage / "raw.wav"
        payload = self.payload["raw.wav"]
        raw.write_bytes(header(self.rate, 1, self.frames) + payload + b"\0")
        reviewed = self.invoke()
        wet = self.stage / "wet.wav"
        wet.write_bytes(wet.read_bytes() + b"new-tail")
        self.recover(reviewed["reviewSHA256"], error="review_not_confirmed_or_source_changed")
        self.assertFalse(self.output.exists())
        fresh = self.invoke()
        self.output.mkdir()
        sentinel = self.output / "keep.txt"
        sentinel.write_bytes(b"do not replace")
        self.recover(fresh["reviewSHA256"], error="recovery_output_already_exists")
        self.assertEqual(sentinel.read_bytes(), b"do not replace")

    @unittest.skipUnless(os.name == "posix", "requires symlink permission")
    def test_never_follow_source_symlinks(self):
        fp = self.stage / "raw.wav"
        copy = self.root / "linked"
        fp.rename(copy)
        fp.symlink_to(copy)
        self.invoke(error="linked_entry")

    def freeze_synthetic_writer(self, *, alternate=False):
        exe = Path(os.environ["VOX_RECOVERY_FIXTURE"]).resolve(strict=True)
        isolated = self.root / ("other-writer-lab" if alternate else "writer-lab")
        isolated.mkdir()
        command = [str(exe), str(isolated)] + (["--alternate-pcm"] if alternate else [])
        p = subprocess.run(command, capture_output=True, encoding="utf-8", timeout=30)
        self.assertEqual(p.returncode, 0, p.stderr or p.stdout)
        self.stage = isolated / "snapshots" / p.stdout.strip()
        self.frames = 44101
        self.records = {name: (W[name], pcm24(values) * self.frames) for name, values in (
            ("raw.wav", [-(1 << 21) if alternate else 1 << 21]), ("dry.wav", [-(1 << 20)]),
            ("wet.wav", [1 << 22, -(1 << 22)]), ("mix.wav", [1 << 20, 3 << 20]))}

    @unittest.skipUnless(os.environ.get("VOX_RECOVERY_FIXTURE"), "native writer fixture path not supplied")
    def test_real_writer_checkpoint_on_synthetic_pcm(self):
        self.freeze_synthetic_writer()
        inspected = self.invoke()
        self.assertEqual((inspected["checkpointFrames"], inspected["firstFrame"]), (self.frames, self.first))
        self.recover(inspected["reviewSHA256"])
        self.check_output()

    @unittest.skipUnless(os.environ.get("VOX_RECOVERY_FIXTURE"), "native writer fixture path not supplied")
    def test_verify_binds_to_saved_checkpoint_not_another_valid_copy(self):
        option = "--expect-checkpoint-sha256"
        self.freeze_synthetic_writer()
        original = self.invoke()
        self.recover(original["reviewSHA256"])
        first_output = self.output
        first_result = self.invoke("verify")
        self.stage.rename(self.root / "first-stage-offline")
        self.output = self.root / "second-recovered"
        self.freeze_synthetic_writer(alternate=True)
        other = self.invoke()
        self.assertNotEqual(original["checkpointSHA256"], other["checkpointSHA256"])
        self.recover(other["reviewSHA256"])
        self.stage.rename(self.root / "second-stage-offline")
        self.assertEqual(self.invoke("verify"), first_result)
        before = {p.name: p.read_bytes() for p in self.output.iterdir()}
        self.invoke("verify", option, original["checkpointSHA256"], error="unexpected_recovery_checkpoint")
        self.invoke("verify", option, "", error="invalid_expected_checkpoint_sha256")
        self.invoke("verify", option, "g" * 64, error="invalid_expected_checkpoint_sha256")
        expected = dict(first_result, matchedCheckpointSHA256=other["checkpointSHA256"])
        self.assertEqual(self.invoke("verify", option, other["checkpointSHA256"]), expected)
        self.assertEqual({p.name: p.read_bytes() for p in self.output.iterdir()}, before)
        self.output = first_output.rename(self.root / "first portable copy")
        self.assertEqual(self.invoke("verify", option, original["checkpointSHA256"]),
                         dict(first_result, matchedCheckpointSHA256=original["checkpointSHA256"]))
        wav = self.output / "raw.wav"
        broken = bytearray(wav.read_bytes())
        broken[44] ^= 1
        wav.write_bytes(broken)
        self.invoke("verify", option, original["checkpointSHA256"], error="prefix_digest_mismatch")
        self.assertEqual(wav.read_bytes(), bytes(broken))

    @contextmanager
    def terminal(self, *, paths=True, extra=()):
        if os.name != "posix":
            self.skipTest("real PTY fixture requires POSIX")
        import pty
        import select

        env = dict(os.environ, PYTHONIOENCODING="utf-8")
        command = [sys.executable, "-B", str(CLI), "guided"]
        if paths:
            command += ["--stage", str(self.stage), "--output", str(self.output)]
        command.extend(extra)
        master, slave = pty.openpty()
        process = None
        chunks = bytearray()

        def read(expect_text=None):
            wanted = expect_text.encode("utf-8") if expect_text else None
            until = monotonic() + 8
            while not wanted or wanted not in chunks:
                if not select.select([master], [], [], max(0, until - monotonic()))[0]:
                    self.fail(f"guided terminal timed out: {chunks.decode('utf-8', 'replace')}")
                try:
                    data = os.read(master, 8192)
                except OSError as error:
                    if error.errno != errno.EIO:
                        raise
                    data = b""
                if not data:
                    break
                chunks.extend(data)
            output = chunks.decode("utf-8", errors="replace")
            if expect_text:
                self.assertIn(expect_text, output)
            return output

        def enter(text):
            os.write(master, (text + "\n").encode("utf-8"))

        def finish(code=0):
            output = read()
            self.assertEqual(process.wait(timeout=5), code, output)
            return output

        try:
            process = subprocess.Popen(command, cwd=self.root, env=env,
                                       stdin=slave, stdout=slave, stderr=slave)
            os.close(slave)
            slave = -1
            yield read, enter, finish
        finally:
            if slave >= 0:
                os.close(slave)
            if process is not None and process.poll() is None:
                process.kill()
                process.wait()
            os.close(master)

    def test_guided_noninteractive_never_exports_from_piped_confirmation(self):
        before = self.contents()
        p = subprocess.run([sys.executable, "-B", str(CLI), "guided",
                            "--stage", str(self.stage), "--output", str(self.output)],
                           input="EXPORT\n", cwd=self.root, capture_output=True, encoding="utf-8",
                           env=dict(os.environ, PYTHONIOENCODING="utf-8"), timeout=8)
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertFalse(p.stdout)
        self.assertIn("[interactive_terminal_required]", p.stderr)
        self.assertFalse(self.output.exists())
        self.assertEqual(self.contents(), before)

    @unittest.skipUnless(os.environ.get("VOX_RECOVERY_FIXTURE"), "native writer fixture path not supplied")
    def test_guided_real_writer_checkpoint_preview_and_confirmation(self):
        self.freeze_synthetic_writer()
        (self.stage / "take.checkpoint.pending").write_bytes(b"interrupted next checkpoint")
        self.output = self.root / "试听副本 空格-recovered"
        before = self.contents()
        with self.terminal(paths=False) as (see, enter, finish):
            see("中断目录路径")
            enter(str(self.stage))
            see("新目标目录路径")
            enter(str(self.output))
            preview = see("确认 [EXPORT")
            self.assertIn("部分副本", preview)
            self.assertIn("1.000022 秒 · 44101 帧 · 44100 Hz · 24-bit PCM", preview)
            self.assertIn("[739, 44840)", preview)
            self.assertIn("试听副本 空格-recovered", preview)
            for track in ("raw.wav · 原始干声 · 单声道", "dry.wav · 对齐干声 · 单声道",
                          "wet.wav · 湿声 · 立体声", "mix.wav · 混音 · 立体声"):
                self.assertIn(track, preview)
            self.assertIn("未提交的检查点已忽略", preview)
            self.assertFalse(self.output.exists())
            self.assertEqual(self.contents(), before)
            enter("EXPORT")
            receipt = finish()
            self.assertIn("已另存部分副本", receipt)
            pin = sha(before[FILE])
            self.assertIn(f"checkpointSHA256={pin}", receipt)
        self.assertEqual(self.invoke("verify", "--expect-checkpoint-sha256", pin)["matchedCheckpointSHA256"], pin)
        self.check_output()
        self.assertEqual(self.contents(), before)

    def test_guided_decline_and_invalid_input_are_read_only(self):
        before = self.contents()
        with self.terminal() as (see, enter, finish):
            see("确认 [EXPORT")
            enter("")
            self.assertIn("已取消", finish())
        self.assertFalse(self.output.exists())
        self.assertEqual(self.contents(), before)
        self.output.mkdir()
        kept = self.output / "keep.txt"
        kept.write_bytes(b"keep this file")
        with self.terminal() as (_, _, finish):
            view = finish(1)
            self.assertNotIn("确认 [EXPORT", view)
            self.assertIn("[recovery_output_already_exists]", view)
        self.assertEqual(list(self.output.iterdir()), [kept])
        self.assertEqual(kept.read_bytes(), b"keep this file")
        self.assertEqual(self.contents(), before)
        with self.terminal(paths=False) as (see, enter, finish):
            see("中断目录路径")
            enter("")
            self.assertIn("[recovery_path_required]", finish(1))
        self.assertEqual(self.contents(), before)
        with self.terminal(extra=("--stage", "")) as (_, _, finish):
            view = finish(1)
            self.assertIn("[recovery_path_required]", view)
            self.assertNotIn("正在只读校验", view)
        self.assertEqual(self.contents(), before)

    def test_guided_stale_preview_refuses_even_an_unverified_tail_change(self):
        with self.terminal() as (see, enter, finish):
            see("确认 [EXPORT")
            with (self.stage / "raw.wav").open("ab") as audio:
                audio.write(b"late unverified data")
            before = self.contents()
            enter("EXPORT")
            view = finish(1)
            self.assertIn("[review_not_confirmed_or_source_changed]", view)
            self.assertNotIn("已另存部分副本", view)
        self.assertFalse(self.output.exists())
        self.assertEqual(self.contents(), before)

    @unittest.skipUnless(os.name == "posix" and os.getuid() != 0, "POSIX unprivileged permissions")
    def test_guided_real_directory_permission_refusal(self):
        parent = self.root / "no writes"
        parent.mkdir()
        self.output = parent / "blocked-recovered"
        before = self.contents()
        parent.chmod(0o500)
        try:
            with self.terminal() as (see, enter, finish):
                see("确认 [EXPORT")
                enter("EXPORT")
                view = finish(1)
                self.assertIn("[recovery_permission_denied]", view)
                self.assertNotIn("已另存部分副本", view)
            self.assertEqual(list(parent.iterdir()), [])
            self.assertEqual(self.contents(), before)
        finally:
            parent.chmod(0o700)


if __name__ == "__main__":
    unittest.main()
