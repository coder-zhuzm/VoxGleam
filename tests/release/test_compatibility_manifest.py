"""Test the aggregate report against synthetic files, not installed software."""
import json
import os
import subprocess
import sys
import unittest

sys.dont_write_bytecode = True
import test_archive_candidate as archive_fixture
import test_stage_macos as mac_fixture
import test_transaction_update as win_fixture

SCRIPT = archive_fixture.RELEASE / "compatibility_manifest.py"


@unittest.skipUnless(os.name == "posix", "aggregate manifest checks real POSIX bundle modes")
class ReleaseCompatibility(unittest.TestCase):
    def setUp(self):
        self.fixture = archive_fixture.ArchiveCandidate()
        self.fixture.setUp()
        self.addCleanup(self.fixture.doCleanups)
        self.mac = self.fixture.mac()
        commit = json.loads(self.mac[3].read_bytes())["sourceCommitClaim"]
        self.desktop = self.windows("desktop", commit)
        self.cli = self.windows("cli", commit)
        self.inputs = {"win-desktop": self.desktop, "win-cli": self.cli, "mac-desktop": self.mac}
        self.anchors = {key: self.digest(value[3]) for key, value in self.inputs.items()}

    @staticmethod
    def digest(path):
        return archive_fixture.digest(path.read_bytes())

    def windows(self, component, commit):
        source = self.fixture.windows(component)
        self.write_component_receipt(source, commit)
        return source

    def write_component_receipt(self, source, commit):
        _, component, stage, receipt = source
        _, output = self.fixture.cli(
            "stage_windows.py", "verify", "--package", component, "--stage", stage,
            "--source-commit", commit, "--program-sha256", self.digest(stage / archive_fixture.WIN_NAMES[component]),
            "--meter-commit", win_fixture.METER_COMMIT, "--meter-sha256", self.digest(stage / win_fixture.METER))
        receipt.write_text(output, encoding="utf-8")

    def invoke(self, *, extra=(), error=None):
        args = []
        for profile, (_, _, stage, receipt) in self.inputs.items():
            args.extend(("--"+profile, str(stage), str(receipt), self.anchors[profile]))
        args.extend(map(str, extra))
        p = subprocess.run([sys.executable, "-B", str(SCRIPT), *args], cwd=self.fixture.temp,
                           capture_output=True, encoding="utf-8", timeout=20)
        self.assertEqual(p.returncode, 1 if error else 0, p.stderr or p.stdout)
        self.assertEqual(p.stdout if error else p.stderr, "")
        self.assertNotIn("private-vox-", p.stdout + p.stderr)
        data = json.loads(p.stderr if error else p.stdout)
        self.assertEqual(data["distribution"], "blocked")
        if error:
            self.assertEqual(data["error"], error)
        return data

    def file_snapshot(self):
        roots = (self.fixture.temp, self.mac[2])
        return {path: self.digest(path) for root in roots for path in root.rglob("*") if path.is_file()}

    def zip_evidence(self, key, name):
        source = self.inputs[key]
        out = self.fixture.temp / name
        out.mkdir()
        report = self.fixture.archive(source, output=out)
        zip_path = out / report["archive"]["name"]
        record = self.fixture.temp / (name + ".json")
        record.write_text(json.dumps(report, sort_keys=True) + "\n", encoding="utf-8")
        return ("--zip-evidence", key, zip_path, self.digest(zip_path), record, self.digest(record))

    def test_three_exact_profiles_and_no_report_writes(self):
        before = self.file_snapshot()
        report = self.invoke()
        self.assertEqual([p["profile"] for p in report["profiles"]], list(self.inputs))
        for profile in report["profiles"]:
            key = profile["profile"]
            self.assertEqual(profile["stageReceiptSHA256"], self.anchors[key])
            self.assertEqual(profile["zipReproducibility"]["status"], "not_checked")
            self.assertEqual(profile["publisherSigning"], "not_verified")
            self.assertEqual(profile["nativeSmoke"], "not_verified")
            self.assertTrue(profile["manualBlockers"])
            expected = "not_verified" if key == "mac-desktop" else "not_applicable_to_windows"
            self.assertEqual(profile["notarization"], expected)
        mac = report["macDmgReadiness"]
        self.assertIs(mac["proposedImage"]["created"], False)
        self.assertEqual(mac["releaseGates"]["bundleNotarization"], "not_verified")
        self.assertEqual(self.file_snapshot(), before)

    def test_two_archives_match_without_claiming_independent_rebuild(self):
        first = self.zip_evidence("win-desktop", "zip-one")
        second = self.zip_evidence("win-desktop", "zip-two")
        single = self.invoke(extra=first)["profiles"][0]["zipReproducibility"]
        self.assertEqual(single["status"], "one_archive_verified")
        before = self.file_snapshot()
        pair = self.invoke(extra=first+second)["profiles"][0]["zipReproducibility"]
        self.assertEqual(pair["status"], "two_archive_digests_match")
        self.assertEqual(pair["independentRebuildProvenance"], "not_attested")
        self.assertEqual([proof["archiveSHA256"] for proof in pair["evidence"]], [first[3], second[3]])
        self.assertEqual(self.file_snapshot(), before)

    def test_changed_receipt_and_unrelated_commit_fail_closed(self):
        receipt = self.cli[3]
        original = receipt.read_bytes()
        receipt.write_bytes(original + b"\n")
        self.invoke(error="stage_receipt_digest_not_confirmed")
        receipt.write_bytes(original)
        self.write_component_receipt(self.cli, "f" * 40)
        self.anchors["win-cli"] = self.digest(receipt)
        self.invoke(error="release_identity_mismatch")

    def test_tampered_archive_or_fabricated_report_rejected(self):
        evidence = self.zip_evidence("win-desktop", "zip")
        path = evidence[2]
        original = path.read_bytes()
        edited = bytearray(original)
        edited[40] ^= 1  # Change one byte without altering trailer or length.
        path.write_bytes(edited)
        self.invoke(extra=evidence, error="zip_archive_digest_mismatch")
        path.write_bytes(original)
        receipt = evidence[4]
        payload = json.loads(receipt.read_bytes())
        payload["publisherTrust"] = "verified"
        receipt.write_text(json.dumps(payload), encoding="utf-8")
        self.invoke(extra=evidence[:-1] + (self.digest(receipt),), error="zip_receipt_mismatch")

    def test_no_unlisted_profiles_or_aliased_inputs(self):
        missing = self.fixture.temp / "unsolicited"
        self.invoke(extra=("--zip-evidence", "unsupported", missing, "0"*64, missing, "0"*64),
                    error="unsupported_zip_profile")
        receipt = self.desktop[3]
        stage = self.desktop[2]
        self.inputs["win-cli"] = (self.cli[0], self.cli[1], stage, receipt)
        self.invoke(error="overlapping_candidate_stages")


if __name__ == "__main__":
    unittest.main()
