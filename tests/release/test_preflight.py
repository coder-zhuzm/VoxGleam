"""Run the public preflight CLI against synthetic, non-runnable staging trees."""
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / "scripts/release/preflight.py"
WIN, MAC = "windows-x64", "macos27-arm64"
APP = "VoxGleam.app/Contents/"
VERSION = re.search(r"project\(VoxGleam VERSION ([\d.]+)", (ROOT / "CMakeLists.txt").read_text()).group(1)


def pe(kind, machine=0x8664, record=False):
    buf = bytearray(512)
    buf[:2] = b"MZ"
    struct.pack_into("<I", buf, 60, 96)
    flags = 2 | (0x2000 if kind == "dll" else 0)
    struct.pack_into("<4sHHIIIHH", buf, 96, b"PE\0\0", machine, 1, 0, 0, 0, 240, flags)
    struct.pack_into("<H", buf, 120, 0x20B)
    struct.pack_into("<H", buf, 188, 3 if kind == "cli" else 2)
    struct.pack_into("<I", buf, 228, 16)
    if record:
        struct.pack_into("<II", buf, 264, 504, 8)
    return bytes(buf)


def mach(kind=2, arch=0x0100000C, platform=1, major=27, record=False):
    commands = struct.pack("<6I", 0x32, 24, platform, major << 16, 27 << 16, 0)
    if record:
        commands += struct.pack("<4I", 0x1D, 16, 72, 8)
    return struct.pack("<8I", 0xFEEDFACF, arch, 0, kind, 1 + record, len(commands), 0, 0) + commands + bytes(8)


class Preflight(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.stage = Path(tmp.name) / "private-user-素材"
        self.stage.mkdir()
        for name in ("LICENSE.txt", "THIRD-PARTY-NOTICES.txt", "QUICKSTART.txt"):
            self.put(name, b"synthetic test document, not a grant")
        self.put("VERSION.txt", VERSION.encode("ascii"))

    def put(self, name, data):
        file = self.stage / name
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_bytes(data)
        return file

    def windows(self):
        self.put("VoxGleam.exe", pe("desktop"))
        self.put("ebur128.dll", pe("dll"))

    def mac(self):
        self.put(APP + "MacOS/VoxGleam", mach(record=True)).chmod(0o755)
        self.put(APP + "Frameworks/libebur128.1.dylib", mach(6))
        self.put(APP + "Info.plist", plistlib.dumps({
            "CFBundlePackageType": "APPL", "CFBundleIdentifier": "app.voxgleam.desktop",
            "CFBundleExecutable": "VoxGleam", "CFBundleShortVersionString": VERSION}))

    def invoke(self, target=WIN, *, error=None, verify=None):
        argv = [sys.executable, str(TOOL), "--stage", str(self.stage),
                "--source-commit", "e" * 40, "--target", target]
        if verify:
            argv.extend(("--verify", str(verify)))
        p = subprocess.run(argv, capture_output=True, text=True, timeout=10)
        self.assertEqual(p.returncode, int(bool(error)), p.stderr or p.stdout)
        self.assertEqual(p.stdout if error else p.stderr, "")
        self.assertNotIn("private-user", p.stdout + p.stderr)
        data = json.loads(p.stderr if error else p.stdout)
        self.assertEqual(data["distribution"], "blocked")
        if error:
            self.assertEqual(error, data["error"])
        return data, p.stdout

    def test_stable_hashes_compare_and_tamper(self):
        self.windows()
        report, first = self.invoke()
        self.assertEqual(report["cli"], "not_included")
        self.assertEqual(report["vst3"], "not_included")
        self.assertFalse(report["files"]["VoxGleam.exe"]["embeddedSignatureRecord"])
        self.assertEqual(hashlib.sha256(pe("dll")).hexdigest(), report["files"]["ebur128.dll"]["sha256"])
        self.assertEqual(set(report["expectedDependencyCommits"]), {"Juce", "Ebur128"})
        saved = self.stage.parent / "receipt.json"
        saved.write_text(first, encoding="utf-8")
        self.assertEqual(first, self.invoke(verify=saved)[1])
        self.put("VoxGleam.exe", pe("desktop")[:-1] + b"!")
        self.invoke(error="receipt_mismatch", verify=saved)

    def test_optional_cli_requires_meter_and_no_substitution(self):
        self.windows()
        self.put("tools/voxgleam-cli.exe", pe("cli"))
        self.invoke(error="cli_requires_private_meter")
        self.put("tools/ebur128.dll", pe("dll") + b"+")
        self.invoke(error="different_cli_meter")
        self.put("tools/ebur128.dll", pe("dll"))
        self.assertEqual(self.invoke()[0]["cli"], "header_checked")
        self.put("VoxGleam.exe", pe("cli"))
        self.invoke(error="pe_role")

    def test_pe_abi_and_signature_marker_not_trust(self):
        self.windows()
        self.put("VoxGleam.exe", pe("desktop", record=True))
        report, _ = self.invoke()
        self.assertTrue(report["files"]["VoxGleam.exe"]["embeddedSignatureRecord"])
        self.assertIn("signature_trust", report["unchecked"])
        self.put("ebur128.dll", pe("desktop"))
        self.invoke(error="pe_role")
        self.put("ebur128.dll", pe("dll", 0x14C))
        self.invoke(error="not_pe_x64")
        self.put("ebur128.dll", b"MZ")
        self.invoke(error="bad_pe")

    def test_docs_and_version(self):
        self.windows()
        self.put("VERSION.txt", b"99.99.99")
        self.invoke(error="source_version_mismatch")
        self.put("VERSION.txt", VERSION.encode("ascii"))
        self.put("LICENSE.txt", b"  ")
        self.invoke(error="empty_document")
        (self.stage / "LICENSE.txt").unlink()
        self.invoke(error="missing:LICENSE.txt")

    def test_unexpected_content_is_not_disclosed(self):
        self.windows()
        (self.stage / "VoxGleam.vst3").mkdir()
        self.invoke(error="unexpected_directory")
        (self.stage / "VoxGleam.vst3").rmdir()
        self.put("private-user-input.wav", b"private")
        self.invoke(error="unexpected_file")

    def test_links_are_never_followed(self):
        self.windows()
        target = self.stage / "LICENSE.txt"
        if os.name == "posix":
            (self.stage / "export.wav").symlink_to(target)
            self.invoke(error="linked_entry")
            (self.stage / "export.wav").unlink()
        os.link(target, self.stage.parent / "other")
        self.invoke(error="not_private_file")

    def test_mac_metadata_and_platform(self):
        self.mac()
        report, _ = self.invoke(MAC)
        gui = APP + "MacOS/VoxGleam"
        self.assertEqual(report["files"][gui]["minimumMacOS"], "27.0.0")
        self.assertTrue(report["files"][gui]["embeddedSignatureRecord"])
        for blob, failure in [(mach(arch=0x01000007), "not_thin_arm64"),
                              (mach(kind=6), "mach_role"),
                              (mach(platform=2), "macos_27_required"),
                              (mach(major=28), "macos_27_required"),
                              (mach()[:38], "mach_commands")]:
            with self.subTest(error=failure):
                self.put(gui, blob).chmod(0o755)
                self.invoke(MAC, error=failure)
        self.put(gui, mach()).chmod(0o755)
        self.put(APP + "Info.plist", plistlib.dumps({"CFBundleIdentifier": "unexpected"}))
        self.invoke(MAC, error="bundle_identity")

    @unittest.skipUnless(os.name == "posix", "requires POSIX file modes")
    def test_not_executable(self):
        self.mac()
        (self.stage / (APP + "MacOS/VoxGleam")).chmod(0o644)
        self.invoke(MAC, error="macos_not_executable")

    def test_mac_missing_dylib(self):
        self.mac()
        meter = APP + "Frameworks/libebur128.1.dylib"
        (self.stage / meter).unlink()
        self.invoke(MAC, error="missing:" + meter)


if __name__ == "__main__":
    unittest.main()
