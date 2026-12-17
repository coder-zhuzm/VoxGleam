"""Drive the read-only inspector with hand-built scratch journals and synthetic slots."""
import os
import json
import shutil
import subprocess
import sys
import unittest

import test_archive_candidate as archive_fixture
import test_stage_macos as mac_fixture
import test_transaction_update as fixture


class TransactionInspection(unittest.TestCase):
    def setUp(self):
        self.fixture = fixture.TransactionUpdate()
        self.fixture.setUp()
        self.addCleanup(self.fixture.doCleanups)
        self.store = self.fixture.store
        self.slots = self.store / "slots"
        self.slots.mkdir(parents=True)
        self.journal = self.store / "state.json"
        self.copy_slot("base", self.fixture.old, self.fixture.old_receipt)

    def copy_slot(self, name, tree, receipt):
        slot = self.slots / name
        shutil.copytree(tree, slot / "tree")
        shutil.copyfile(receipt, slot / "receipt.json")

    def journal_for(self, phase, target="windows-x64"):
        versions = {"base": fixture.OLD_VERSION, "candidate": fixture.baseline.VERSION}
        layout = {"initialized": (0, "base", ("base",)),
                  "prepared": (1, "base", ("base", "candidate")),
                  "committed": (2, "candidate", ("base", "candidate")),
                  "rolled_back": (3, "base", ("base", "candidate"))}
        generation, active, names = layout[phase]
        fixture.put_json(self.journal, {
            "schema": 1, "kind": "voxgleam-local-transaction-store", "storeId": "1" * 32,
            "target": target, "component": "desktop", "phase": phase,
            "generation": generation, "activeSlot": active,
            "slots": {name: {"version": versions[name],
                             "receiptSHA256": fixture.sha(self.slots / name / "receipt.json")} for name in names},
        })
        self.anchor = fixture.sha(self.journal)

    def second_slot(self):
        self.copy_slot("candidate", self.fixture.new, self.fixture.new_receipt)

    def snapshot(self):
        root = self.fixture.root
        return {p.relative_to(root).as_posix(): (p.lstat().st_mtime_ns, p.lstat().st_mode,
                os.readlink(p) if p.is_symlink() else fixture.sha(p) if p.is_file() else None)
                for p in root.rglob("*")}

    def check(self, problem=False, error=None, other_store=None):
        before = self.snapshot()
        script = fixture.RELEASE / "transaction_inspect.py"
        result = subprocess.run([sys.executable, "-B", str(script), "--store", str(other_store or self.store),
                                 "--expect-state-sha256", self.anchor],
                                cwd=self.fixture.root, capture_output=True, encoding="utf-8", timeout=15)
        self.assertEqual(result.returncode, int(bool(problem or error)), result.stderr or result.stdout)
        self.assertNotIn("private-vox-txn-", result.stdout + result.stderr)
        self.assertEqual(result.stdout if error else result.stderr, "")
        payload = json.loads(result.stderr if error else result.stdout)
        self.assertFalse(payload["updateAuthorized"])
        self.assertEqual(payload["distribution"], "blocked")
        if error:
            self.assertEqual(payload["error"], error)
        else:
            self.assertFalse(payload["installedApplicationChanged"])
            self.assertFalse(payload["snapshotIsLease"])
            self.assertFalse(payload["restoreTested"])
            self.assertEqual(payload["stateSHA256"], self.anchor)
        self.assertEqual(self.snapshot(), before)  # includes original source trees and every slot
        return payload

    def test_all_journal_phases_without_transition(self):
        self.journal_for("initialized")
        expected = self.check()
        self.assertEqual(expected["slots"]["candidate"]["status"], "not_expected")
        self.second_slot()
        for phase, active in (("prepared", "base"), ("committed", "candidate"), ("rolled_back", "base")):
            with self.subTest(phase=phase):
                self.journal_for(phase)
                expected = self.check()
                self.assertEqual(expected["journalActiveSlot"], active)
                self.assertEqual(expected["phase"], phase)
                self.assertEqual(expected["status"], "journal_and_slots_consistent")
                self.assertTrue(all(entry["status"] == "receipt_and_files_match"
                                    for entry in expected["slots"].values()))

    def test_interrupted_prepare_retains_lock_and_ignores_unjournalled_candidate(self):
        self.journal_for("initialized")
        (self.slots / "candidate").mkdir()
        (self.slots / "candidate" / "receipt.json").write_bytes(b"not even JSON")
        (self.store / ".transaction-lock").mkdir()
        (self.store / ".journal-remnant").write_bytes(b"partial")
        result = self.check(problem=True)
        self.assertEqual(result["status"], "attention_required")
        self.assertEqual(result["slots"]["base"]["status"], "receipt_and_files_match")
        self.assertEqual(result["slots"]["candidate"], {"status": "untracked"})
        self.assertEqual(result["blockingObservations"],
                         ["transaction_lock_present", "unexpected_store_entries", "candidate_untracked"])

    def test_candidate_receipt_damaged_does_not_obscure_verified_backup(self):
        self.second_slot()
        self.journal_for("committed")
        target = self.slots / "candidate" / "receipt.json"
        target.write_bytes(target.read_bytes() + b"\n")
        result = self.check(problem=True)
        self.assertEqual(result["journalActiveSlot"], "candidate")
        self.assertEqual(result["slots"]["base"]["status"], "receipt_and_files_match")
        self.assertEqual(result["slots"]["candidate"]["reason"], "slot_receipt_changed")

    def test_missing_backup_with_valid_candidate(self):
        self.second_slot()
        self.journal_for("committed")
        (self.slots / "base").rename(self.fixture.root / "backup-offline")
        result = self.check(problem=True)
        self.assertEqual(result["blockingObservations"], ["base_missing"])
        self.assertEqual(result["slots"]["candidate"]["status"], "receipt_and_files_match")

    def test_payload_tamper_and_extra_slot_are_reported_independently(self):
        self.second_slot()
        self.journal_for("prepared")
        p = self.slots / "base" / "tree" / fixture.PROGRAM
        p.write_bytes(p.read_bytes()[:-1] + b"x")
        (self.slots / "unrelated").mkdir()
        result = self.check(problem=True)
        self.assertEqual(result["blockingObservations"], ["unexpected_slot_entries", "base_not_verified"])
        self.assertEqual(result["slots"]["base"]["reason"], "rollback_digest_mismatch")
        self.assertEqual(result["slots"]["candidate"]["status"], "receipt_and_files_match")

    def test_wrong_anchor_never_reports_slot_health(self):
        self.second_slot()
        self.journal_for("prepared")
        self.journal.write_bytes(self.journal.read_bytes() + b"\n")
        result = self.check(error="transaction_state_changed")
        self.assertNotIn("slots", result)

    def test_partial_backup_missing_payload_file(self):
        self.journal_for("initialized")
        (self.slots / "base" / "tree" / fixture.METER).unlink()
        result = self.check(problem=True)
        self.assertEqual(result["slots"]["base"]["reason"], "rollback_inventory_mismatch")
        self.assertEqual(result["slots"]["candidate"]["status"], "not_expected")

    @unittest.skipUnless(os.name == "posix", "fixture needs POSIX executable bits")
    def test_mac_backup_lost_execute_mode(self):
        builder = archive_fixture.ArchiveCandidate()
        builder.setUp()
        self.addCleanup(builder.doCleanups)
        target, _, tree, receipt = builder.mac()
        (self.slots / "base").rename(self.fixture.root / "unused-windows-backup")
        self.copy_slot("base", tree, receipt)
        record = self.slots / "base" / "receipt.json"
        old = json.loads(record.read_bytes())
        old["projectVersion"] = fixture.OLD_VERSION
        version = self.slots / "base" / "tree" / "VERSION.txt"
        version.write_bytes((fixture.OLD_VERSION + "\n").encode("ascii"))
        old["files"]["VERSION.txt"] = {"size": version.stat().st_size, "sha256": fixture.sha(version)}
        fixture.put_json(record, old)
        self.journal_for("initialized", target)
        self.check()
        executable = self.slots / "base" / "tree" / mac_fixture.GUI
        executable.chmod(0o600)
        result = self.check(problem=True)
        self.assertEqual(result["slots"]["base"]["reason"], "rollback_macos_executable_mode")

    def test_unexpected_root_name_is_not_treated_as_a_scratch_store(self):
        self.journal_for("initialized")
        self.check(error="not_a_transaction_store_name", other_store=self.fixture.old)

    @unittest.skipUnless(os.name == "posix", "fixture needs POSIX symlinks")
    def test_slot_container_link_not_followed(self):
        self.second_slot()
        self.journal_for("committed")
        detached = self.slots.rename(self.fixture.root / "unexpected-target")
        self.slots.symlink_to(detached, target_is_directory=True)
        result = self.check(problem=True)
        self.assertEqual(result["blockingObservations"], ["slot_directory_missing_or_unreadable"])
        self.assertTrue(all(entry["status"] == "not_inspected" for entry in result["slots"].values()))


if __name__ == "__main__":
    unittest.main()
