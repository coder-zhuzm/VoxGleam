"""CLI recovery against interrupted temporary snapshots of synthetic PCM24."""
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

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
        command = [sys.executable, "-B", str(CLI), mode, "--stage", str(self.stage), *args]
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

    @unittest.skipUnless(os.environ.get("VOX_RECOVERY_FIXTURE"), "native writer fixture path not supplied")
    def test_real_writer_checkpoint_on_synthetic_pcm(self):
        exe = Path(os.environ["VOX_RECOVERY_FIXTURE"]).resolve(strict=True)
        isolated = self.root / "writer-lab"
        isolated.mkdir()
        p = subprocess.run([str(exe), str(isolated)], capture_output=True, encoding="utf-8", timeout=30)
        self.assertEqual(p.returncode, 0, p.stderr or p.stdout)
        self.stage = isolated / "snapshots" / p.stdout.strip()
        self.frames = 44101
        self.records = {name: (W[name], pcm24(values) * self.frames) for name, values in (
            ("raw.wav", [1 << 21]), ("dry.wav", [-(1 << 20)]),
            ("wet.wav", [1 << 22, -(1 << 22)]), ("mix.wav", [1 << 20, 3 << 20]))}
        inspected = self.invoke()
        self.assertEqual((inspected["checkpointFrames"], inspected["firstFrame"]), (self.frames, self.first))
        self.recover(inspected["reviewSHA256"])
        self.check_output()


if __name__ == "__main__":
    unittest.main()
