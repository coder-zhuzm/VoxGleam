"""Exercise the read-only DMG layout report with non-runnable Mach-O fixtures."""
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
import test_preflight as baseline
import test_stage_macos as mac_fixture

SCRIPT = baseline.ROOT / "scripts/release/dmg_readiness.py"


@unittest.skipUnless(os.name == "posix", "requires actual POSIX bundle mode bits")
class DmgReadiness(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="private-vox-dmg-")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve(strict=True)
        fixture = mac_fixture.Stage()
        fixture.setUp()
        self.addCleanup(fixture.doCleanups)
        self.stage = fixture.output
        self.receipt = self.root / "mac-receipt.json"
        _, output = fixture.run_cli()
        self.receipt.write_text(output, encoding="utf-8")

    def invoke(self, *, expected=None, error=None):
        verified = hashlib.sha256(self.receipt.read_bytes()).hexdigest()
        args = [sys.executable, "-B", str(SCRIPT), "--stage", str(self.stage), "--receipt", str(self.receipt),
                "--expected-receipt-sha256", expected or verified]
        result = subprocess.run(args, cwd=self.root, capture_output=True, encoding="utf-8", timeout=20)
        self.assertEqual(result.returncode, 1 if error else 0, result.stderr or result.stdout)
        self.assertEqual(result.stdout if error else result.stderr, "")
        self.assertNotIn("private-vox-dmg-", result.stderr + result.stdout)
        report = json.loads(result.stderr if error else result.stdout)
        self.assertEqual(report["distribution"], "blocked")
        if error:
            self.assertEqual(report["error"], error)
        return report

    def test_layout_only_and_no_writes(self):
        originals = {path: path.read_bytes() for location in (self.stage, self.root)
                     for path in location.rglob("*") if path.is_file()}
        report = self.invoke()
        image = report["proposedImage"]
        self.assertEqual(image["name"], f"VoxGleam-{baseline.VERSION}-macos27-arm64-desktop.dmg")
        self.assertEqual(image["architecture"], "arm64")
        self.assertEqual(image["bundleIdentifier"], "app.voxgleam.desktop")
        self.assertIs(image["created"], False)
        self.assertIs(image["mounted"], False)
        self.assertIsNone(image["sha256"])
        expected = json.loads(self.receipt.read_bytes())["files"]
        self.assertEqual([item["path"] for item in image["layout"]], sorted(expected))
        for item in image["layout"]:
            self.assertEqual(item["sha256"], expected[item["path"]]["sha256"])
        self.assertTrue(all(not value.startswith("pass") for value in report["releaseGates"].values()))
        self.assertEqual({path: path.read_bytes() for location in (self.stage, self.root)
                          for path in location.rglob("*") if path.is_file()}, originals)

    def test_unconfirmed_or_fabricated_receipt_is_rejected(self):
        self.invoke(expected="0" * 64, error="receipt_digest_not_confirmed")
        fabricated = json.loads(self.receipt.read_bytes())
        fabricated["trustedPublisherSignature"] = True
        self.receipt.write_text(json.dumps(fabricated), encoding="utf-8")
        self.invoke(error="candidate_receipt_mismatch")

    def test_non_arm64_stage_is_rejected(self):
        desktop = self.stage / mac_fixture.GUI
        data = bytearray(desktop.read_bytes())
        struct.pack_into("<I", data, 4, 0x01000007)
        desktop.write_bytes(data)
        self.invoke(error="not_thin_arm64")


if __name__ == "__main__":
    unittest.main()
