"""Exercise D8's local journal only, with non-runnable temporary x64 PE fixtures."""
import copy
from datetime import datetime, timedelta, timezone
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
import test_preflight as baseline

RELEASE = baseline.ROOT / "scripts/release"
METER_COMMIT = "67b33abe1558160ed76ada1322329b0e9e058b02"
OLD_VERSION = "0.0.9"
PROGRAM, METER = "VoxGleam.exe", "ebur128.dll"
TEXT_RAW, TEXT_RVA, DATA_RAW, DATA_RVA = 0x200, 0x1000, 0x400, 0x2000
EXPORTS = (
    b"ebur128_add_frames_float", b"ebur128_destroy", b"ebur128_get_version",
    b"ebur128_init", b"ebur128_loudness_global", b"ebur128_true_peak",
)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def put_json(path, data):
    path.write_text(json.dumps(data, sort_keys=True) + "\n", encoding="utf-8")


def staged_pe(role, marker=0, *, normal=b"KERNEL32.dll", delayed=None):
    """Extend D8's headers with section/import/export tables, not executable code."""
    image = bytearray(baseline.pe(role)).ljust(0x800, b"\0")
    pe_offset = struct.unpack_from("<I", image, 60)[0]
    opt = pe_offset + 24
    section_table = opt + struct.unpack_from("<H", image, pe_offset + 20)[0]
    struct.pack_into("<H", image, pe_offset + 6, 2)
    struct.pack_into("<II", image, opt + 56, 0x3000, TEXT_RAW)
    for index, (name, rva, raw, size, flags) in enumerate((
        (b".text", TEXT_RVA, TEXT_RAW, 0x200, 0x60000020),
        (b".rdata", DATA_RVA, DATA_RAW, 0x400, 0x40000040),
    )):
        struct.pack_into("<8sIIIIIIHHI", image, section_table + 40 * index,
                         name, size, rva, size, raw, 0, 0, 0, 0, flags)
    # One normal import + a zero terminator. The fixture has no entry point.
    struct.pack_into("<II", image, opt + 112 + 8, DATA_RVA, 40)
    struct.pack_into("<I", image, DATA_RAW + 12, DATA_RVA + 0x40)
    assert len(normal) < 0x40
    image[DATA_RAW + 0x40:DATA_RAW + 0x40 + len(normal) + 1] = normal + b"\0"
    if delayed:
        at, name_at = 0x280, 0x2C0  # Away from the optional export table.
        assert len(delayed) < 0x140
        struct.pack_into("<II", image, opt + 112 + 13 * 8, DATA_RVA + at, 64)
        struct.pack_into("<II", image, DATA_RAW + at, 1, DATA_RVA + name_at)
        image[DATA_RAW + name_at:DATA_RAW + name_at + len(delayed) + 1] = delayed + b"\0"
    image[TEXT_RAW + 0x1FF] = marker
    if role == "dll":
        offsets = (0x80, 0xC0, 0xD0, 0xF0, 0x110, 0x140)
        directory, dll_name, addresses, names, ordinals, cursor = offsets
        struct.pack_into("<II", image, opt + 112, DATA_RVA + directory, 0x180)
        struct.pack_into("<IIHHIIIIIII", image, DATA_RAW + directory,
                         0, 0, 0, 0, DATA_RVA + dll_name, 1, len(EXPORTS), len(EXPORTS),
                         DATA_RVA + addresses, DATA_RVA + names, DATA_RVA + ordinals)
        image[DATA_RAW + dll_name:DATA_RAW + dll_name + 12] = b"ebur128.dll\0"
        for index, name in enumerate(EXPORTS):
            struct.pack_into("<I", image, DATA_RAW + addresses + 4 * index, TEXT_RVA + index)
            struct.pack_into("<I", image, DATA_RAW + names + 4 * index, DATA_RVA + cursor)
            struct.pack_into("<H", image, DATA_RAW + ordinals + 2 * index, index)
            image[DATA_RAW + cursor:DATA_RAW + cursor + len(name) + 1] = name + b"\0"
            cursor += len(name) + 1
    return bytes(image)


class TransactionUpdate(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="private-vox-txn-")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve(strict=True)
        self.old, self.new = self.root / "old", self.root / "new"
        self.old_receipt, self.new_receipt = self.root / "old.json", self.root / "new.json"
        self.activity = self.root / "observed.json"
        self.store = self.root / "voxgleam-local-txn-synthetic"
        self.create_tree(self.old, OLD_VERSION, 9)
        self.create_tree(self.new, baseline.VERSION, 10)
        new, output = self.cli("stage_windows.py", "verify", "--package", "desktop",
                               "--source-commit", "b" * 40, "--program-sha256", sha(self.new / PROGRAM),
                               "--meter-commit", METER_COMMIT, "--meter-sha256", sha(self.new / METER),
                               "--stage", self.new)
        self.new_receipt.write_text(output, encoding="utf-8")
        # Simulate a retained previous-version receipt from the same policy. Only
        # identity and exact old bytes change; never rewrite the shared contract.
        old = copy.deepcopy(new)
        old["projectVersion"], old["sourceCommitClaim"] = OLD_VERSION, "a" * 40
        for name, record in old["files"].items():
            path = self.old / name
            record.update(size=path.stat().st_size, sha256=sha(path))
        put_json(self.old_receipt, old)

    def create_tree(self, tree, version, marker):
        tree.mkdir()
        for name in ("LICENSE.txt", "QUICKSTART.txt", "THIRD-PARTY-NOTICES.txt"):
            (tree / name).write_bytes(b"synthetic D8 fixture, not a distribution grant")
        (tree / "VERSION.txt").write_bytes(version.encode("ascii") + b"\n")
        (tree / PROGRAM).write_bytes(staged_pe("desktop", marker))
        (tree / METER).write_bytes(staged_pe("dll"))

    def cli(self, script, *args, error=None):
        result = subprocess.run([sys.executable, "-B", str(RELEASE / script), *map(str, args)],
                                cwd=self.root, capture_output=True, encoding="utf-8", timeout=15)
        self.assertEqual(result.returncode, 1 if error else 0, result.stderr or result.stdout)
        self.assertNotIn("private-vox-txn-", result.stdout + result.stderr)
        self.assertEqual(result.stdout if error else result.stderr, "")
        report = json.loads(result.stderr if error else result.stdout)
        self.assertEqual(report["distribution"], "blocked")
        if error:
            self.assertEqual(report["error"], error)
        return report, result.stdout

    def observe(self, *, offset=0, recording="idle", streaming="idle"):
        now = datetime.now(timezone.utc) + timedelta(seconds=offset)
        put_json(self.activity, {
            "schema": 1, "kind": "local_operator_observation",
            "observedAtUTC": now.strftime("%Y-%m-%dT%H:%M:%SZ"),
            "recording": recording, "streaming": streaming,
        })

    def step(self, action, *, prior=None, error=None, confirm=None, initial_tree=None, initial_receipt=None):
        initial_tree = initial_tree or self.old
        initial_receipt = initial_receipt or self.old_receipt
        selected = initial_receipt if action in ("init", "rollback") else self.new_receipt
        args = ["--store", self.store, "--confirm-receipt-sha256", confirm or sha(selected)]
        if action == "init":
            args += ["--target", baseline.WIN, "--component", "desktop", "--current-tree", initial_tree,
                     "--current-receipt", initial_receipt]
        else:
            args += ["--expect-state-sha256", prior["stateSHA256"], "--activity", self.activity]
            if action == "prepare":
                args += ["--candidate-tree", self.new, "--candidate-receipt", self.new_receipt]
        report, _ = self.cli("transaction_update.py", action, *args, error=error)
        self.assertIs(report["updateAuthorized"], False)
        if not error:
            self.assertIs(report["installedApplicationChanged"], False)
            self.assertEqual(report["scope"], "owned_scratch_pointer_only")
            self.assert_state(report)
        return report

    def assert_state(self, report):
        state = self.store / "state.json"
        self.assertEqual(sha(state), report["stateSHA256"])
        journal = json.loads(state.read_bytes())
        for key in ("activeSlot", "generation", "phase", "slots", "storeId"):
            self.assertEqual(journal[key], report[key])
        self.assertFalse((self.store / ".transaction-lock").exists())

    def prepared(self):
        initial = self.step("init")
        self.observe()
        return initial, self.step("prepare", prior=initial)

    def committed(self):
        _, prepared = self.prepared()
        self.observe()
        return self.step("commit", prior=prepared)

    def digests(self, tree):
        return {entry.relative_to(tree).as_posix(): sha(entry) for entry in sorted(tree.rglob("*"))
                if entry.is_file()}

    def test_lifecycle_changes_only_private_pointer(self):
        original = self.digests(self.old), self.digests(self.new), sha(self.old_receipt), sha(self.new_receipt)
        initial, prepared = self.prepared()
        slots = self.store / "slots"
        before_commit = self.digests(slots)
        self.assertEqual(self.digests(slots / "base" / "tree"), original[0])
        self.assertEqual(self.digests(slots / "candidate" / "tree"), original[1])
        self.assertEqual(sha(slots / "base" / "receipt.json"), original[2])
        self.assertEqual(sha(slots / "candidate" / "receipt.json"), original[3])
        self.observe()
        committed = self.step("commit", prior=prepared)
        self.observe()
        rolled_back = self.step("rollback", prior=committed)
        for item, generation, phase, active in zip((initial, prepared, committed, rolled_back), range(4),
                ("initialized", "prepared", "committed", "rolled_back"), ("base", "base", "candidate", "base")):
            self.assertEqual((item["generation"], item["phase"], item["activeSlot"]), (generation, phase, active))
        self.assertEqual(self.digests(slots), before_commit)
        self.assertEqual((self.digests(self.old), self.digests(self.new),
                          sha(self.old_receipt), sha(self.new_receipt)), original)

    def test_stale_state_or_unsafe_observation_does_not_commit(self):
        initial, prepared = self.prepared()
        self.observe()
        self.step("commit", prior=initial, error="transaction_state_changed")
        for fields, error in (({"offset": -600}, "stale_or_future_activity_observation"),
                              ({"streaming": "unknown"}, "capture_not_known_idle"),
                              ({"recording": "active"}, "capture_not_known_idle")):
            with self.subTest(fields=fields):
                self.observe(**fields)
                self.step("commit", prior=prepared, error=error)
                self.assert_state(prepared)

    def test_missing_backup_refuses_rollback(self):
        committed = self.committed()
        (self.store / "slots" / "base").rename(self.root / "disconnected-backup")
        self.observe()
        self.step("rollback", prior=committed, error="transaction_backup_missing")
        self.assert_state(committed)

    def test_tampered_candidate_or_backup_refuses_transition(self):
        _, prepared = self.prepared()
        candidate = self.store / "slots" / "candidate" / "tree" / PROGRAM
        initial_bytes = candidate.read_bytes()
        candidate.write_bytes(initial_bytes[:-1] + b"x")  # Same size, different digest.
        self.observe()
        self.step("commit", prior=prepared, error="rollback_digest_mismatch")
        self.assert_state(prepared)
        candidate.write_bytes(initial_bytes)
        self.observe()
        committed = self.step("commit", prior=prepared)
        backup_receipt = self.store / "slots" / "base" / "receipt.json"
        backup_receipt.write_bytes(backup_receipt.read_bytes() + b"\n")
        self.observe()
        self.step("rollback", prior=committed, error="slot_receipt_changed")
        self.assert_state(committed)

    def test_wrong_confirmation_or_same_version_does_not_create_candidate(self):
        initial = self.step("init", initial_tree=self.new, initial_receipt=self.new_receipt)
        self.observe()
        self.step("prepare", prior=initial, confirm="0" * 64, error="candidate_receipt_not_confirmed")
        self.observe()
        self.step("prepare", prior=initial, error="candidate_not_newer")
        self.assert_state(initial)
        self.assertFalse((self.store / "slots" / "candidate").exists())


if __name__ == "__main__":
    unittest.main()
