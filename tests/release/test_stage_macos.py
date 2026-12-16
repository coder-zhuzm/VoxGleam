"""Exercise the actual staging CLI with synthetic, non-runnable Mach-O files."""
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import unittest

import test_preflight as baseline

APP, ROOT, mach = baseline.APP, baseline.ROOT, baseline.mach

METER = APP + "Frameworks/libebur128.1.dylib"
GUI = APP + "MacOS/VoxGleam"
INSTALL = "@loader_path/../Frameworks/libebur128.1.dylib"
OS_LIBRARY = "/usr/lib/libSystem.B.dylib"
PIN = "67b33abe1558160ed76ada1322329b0e9e058b02"


def pathcmd(code, path, fixed=24, version=(0x10206, 0x10000)):
    value = path.encode("ascii") + b"\0"
    total = (fixed + len(value) + 7) & ~7
    tail = struct.pack("<III", 0, *version) if fixed == 24 else b""
    return struct.pack("<III", code, total, fixed) + tail + value.ljust(total - fixed, b"\0")


def image(role, meter_path=INSTALL, link_kind=0xC, extra=(), **kwargs):
    desktop = role == "desktop"
    data = bytearray(mach(2 if desktop else 6, **kwargs)[:56])
    stock = [pathcmd(0xC, OS_LIBRARY)]
    if desktop:
        stock += [pathcmd(0xE, "/usr/lib/dyld", fixed=12)]
        if meter_path:
            stock += [pathcmd(link_kind, meter_path)]
    else:
        stock += [pathcmd(0xD, meter_path)]
    cmds = b"".join((*stock, *extra))
    struct.pack_into("<III", data, 16, 1 + len(stock) + len(extra), 24 + len(cmds), 0x84)
    return bytes(data) + cmds


@unittest.skipUnless(os.name == "posix", "bundle staging requires POSIX file modes")
class Stage(unittest.TestCase):
    def setUp(self):
        # Use D8's baseline documents and app layout, then replace the headers.
        self.fixture = baseline.Preflight()
        self.fixture.setUp()
        self.addCleanup(self.fixture.doCleanups)
        self.fixture.mac()
        self.source = self.fixture.stage
        self.output = self.source.parent / "staged"
        self.source.joinpath(METER).unlink()
        self.source.joinpath(METER).parent.rmdir()
        self.meter = self.source.parent / "compiled-file.1.2.6.dylib"
        self.meter.write_bytes(image("meter"))
        self.app = self.source / GUI
        self.app.write_bytes(image("desktop"))

    def run_cli(self, mode="stage", *, error=None, pin=PIN, digest=None, output=None):
        if digest is None:
            digest = hashlib.sha256(self.meter.read_bytes()).hexdigest()
        argv = [sys.executable, "-B", str(ROOT / "scripts/release/stage_macos.py"), mode,
                "--meter-commit", pin, "--meter-sha256", digest]
        if mode in ("stage", "check-meter"):
            argv += ["--meter", str(self.meter)]
        if mode != "check-meter":
            argv += ["--source-commit", "a"*40]
        if mode == "stage":
            argv += ["--input", str(self.source), "--output", str(output or self.output)]
        if mode == "verify":
            argv += ["--stage", str(self.output)]
        p = subprocess.run(argv, capture_output=True, text=True, timeout=10)
        self.assertEqual(p.returncode, int(bool(error)), p.stderr or p.stdout)
        self.assertEqual(p.stdout if error else p.stderr, "")
        self.assertNotIn("private-user", p.stdout + p.stderr)
        receipt = json.loads(p.stderr if error else p.stdout)
        self.assertEqual(receipt["distribution"], "blocked")
        if error:
            self.assertEqual(receipt["error"], error)
        return receipt, p.stdout

    def test_new_stage_reverify_and_identity(self):
        before = {p.relative_to(self.source): p.read_bytes()
                  for p in self.source.rglob("*") if p.is_file()}
        data, staged = self.run_cli()
        self.assertEqual(staged, self.run_cli("verify")[1])
        self.assertEqual(data["macBundlePolicy"]["runtimeResolution"], "unchecked")
        self.assertIn("signature_trust", data["unchecked"])
        self.assertEqual(self.meter.read_bytes(), (self.output / METER).read_bytes())
        self.assertEqual(before, {p.relative_to(self.source): p.read_bytes()
                                 for p in self.source.rglob("*") if p.is_file()})
        self.assertEqual(data["files"][METER]["sha256"], hashlib.sha256(self.meter.read_bytes()).hexdigest())

    def test_pin_and_exact_digest(self):
        self.run_cli("check-meter")
        self.run_cli(error="meter_pin_mismatch", pin="b"*40)
        self.run_cli(error="meter_digest_mismatch", digest="0"*64)
        self.assertFalse(self.output.exists())

    def test_app_must_link_exact_bundle_path(self):
        for name, code, fault in (
                (None, 0xC, "desktop_meter_load_command"),
                ("@rpath/libebur128.1.dylib", 0xC, "non_bundle_dependency"),
                ("/usr/lib/libebur128.1.dylib", 0xC, "non_bundle_dependency"),
                ("/opt/homebrew/lib/libebur128.1.dylib", 0xC, "non_bundle_dependency"),
                (INSTALL, 0x80000018, "meter_strong_local_load")):
            with self.subTest(fault=fault):
                self.app.write_bytes(image("desktop", name, code))
                self.run_cli(error=fault)
                self.assertFalse(self.output.exists())

    def test_prevents_path_search_on_either_binary(self):
        self.app.write_bytes(image("desktop", extra=(pathcmd(0x8000001C, "/tmp", 12),)))
        self.run_cli(error="mach_search_or_environment_command")
        self.app.write_bytes(image("desktop"))
        self.meter.write_bytes(image("meter", extra=(pathcmd(0x27, "DYLD_LIBRARY_PATH=/tmp", 12),)))
        self.run_cli(error="mach_search_or_environment_command")

    def test_lib_arch_identity_and_non_os_edges(self):
        self.meter.write_bytes(image("meter", arch=0x01000007))
        self.run_cli(error="not_thin_arm64")
        self.meter.write_bytes(image("meter", meter_path="@rpath/libebur128.1.dylib"))
        self.run_cli(error="meter_install_id")
        self.meter.write_bytes(image("meter", extra=(pathcmd(0xC, "/usr/lib/../tmp/a.dylib"),)))
        self.run_cli(error="non_bundle_dependency")
        self.meter.write_bytes(image("meter", extra=(pathcmd(0xC, "@loader_path/a.dylib"),)))
        self.run_cli(error="non_bundle_dependency")

    def test_preexisting_output_or_source_destination(self):
        self.run_cli(error="stage_inside_input", output=self.source / "output")
        self.output.mkdir()
        sentinel = self.output / "sentinel.txt"
        sentinel.write_text("kept", encoding="utf-8")
        self.run_cli(error="unreadable_or_invalid")
        self.assertEqual(sentinel.read_text(encoding="utf-8"), "kept")

    def test_old_signature_resource_excluded(self):
        self.fixture.put(APP + "_CodeSignature/CodeResources", b"not a real signature")
        self.run_cli(error="unexpected_directory")
        self.assertFalse(self.output.exists())

    @unittest.skipUnless(os.name == "posix", "requires symlinks")
    def test_dylib_symlink_not_dereferenced(self):
        original = self.meter
        self.meter = original.with_name("alias.dylib")
        self.meter.symlink_to(original)
        self.run_cli(error="linked_entry")
        self.assertFalse(self.output.exists())

    def test_bundle_meter_change_caught_by_reverification(self):
        baseline = hashlib.sha256(self.meter.read_bytes()).hexdigest()
        self.run_cli()
        (self.output / METER).write_bytes(self.meter.read_bytes() + b"x")
        self.run_cli("verify", error="meter_digest_mismatch", digest=baseline)


if __name__ == "__main__":
    unittest.main()
