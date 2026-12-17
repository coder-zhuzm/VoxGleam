"""Use real release checks on synthetic stages, never build or run a binary."""
import hashlib
import json
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
import unittest
import zipfile

sys.dont_write_bytecode = True
import test_preflight as baseline
import test_stage_macos as mac_fixture
import test_transaction_update as win_fixture

ROOT = baseline.ROOT
RELEASE = ROOT / "scripts/release"
DOCS = {"LICENSE.txt", "QUICKSTART.txt", "THIRD-PARTY-NOTICES.txt", "VERSION.txt"}
WIN_NAMES = {"desktop": "VoxGleam.exe", "cli": "voxgleam-cli.exe"}


def digest(data):
    return hashlib.sha256(data).hexdigest()


class ArchiveCandidate(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="private-vox-archive-")
        self.addCleanup(temp.cleanup)
        self.temp = Path(temp.name).resolve(strict=True)

    def cli(self, script, *args, error=None):
        result = subprocess.run([sys.executable, "-B", str(RELEASE / script), *map(str, args)],
                                cwd=self.temp, capture_output=True, encoding="utf-8", timeout=20)
        self.assertEqual(result.returncode, 1 if error else 0, result.stderr or result.stdout)
        self.assertEqual(result.stdout if error else result.stderr, "")
        self.assertNotIn("private-vox-archive-", result.stderr + result.stdout)
        payload = json.loads(result.stderr if error else result.stdout)
        self.assertEqual(payload["distribution"], "blocked")
        if error:
            self.assertEqual(payload["error"], error)
        return payload, result.stdout

    def windows(self, component="desktop"):
        stage = self.temp / ("windows-" + component)
        stage.mkdir()
        program, meter = stage / WIN_NAMES[component], stage / win_fixture.METER
        program.write_bytes(win_fixture.staged_pe(component))
        meter.write_bytes(win_fixture.staged_pe("dll"))
        for doc in DOCS - {"VERSION.txt"}:
            (stage / doc).write_bytes(b"synthetic archive fixture, not a distribution grant\n")
        (stage / "VERSION.txt").write_bytes((baseline.VERSION + "\n").encode("ascii"))
        source = baseline.WIN, component, stage, self.temp / (component + ".json")
        self.write_windows_receipt(source)
        return source

    def write_windows_receipt(self, source, *, allow_vc=False, error=None):
        _, component, stage, receipt = source
        args = ["--package", component, "--stage", stage, "--source-commit", "c" * 40,
                "--program-sha256", digest((stage / WIN_NAMES[component]).read_bytes()),
                "--meter-commit", win_fixture.METER_COMMIT,
                "--meter-sha256", digest((stage / win_fixture.METER).read_bytes())]
        if allow_vc:
            args.append("--allow-vc-runtime-prerequisite")
        result, output = self.cli("stage_windows.py", "verify", *args, error=error)
        if not error:
            receipt.write_text(output, encoding="utf-8")
        return result

    def mac(self):
        fixture = mac_fixture.Stage()
        fixture.setUp()
        self.addCleanup(fixture.doCleanups)
        _, output = fixture.run_cli()
        receipt = self.temp / "mac.json"
        receipt.write_text(output, encoding="utf-8")
        return baseline.MAC, "desktop", fixture.output, receipt

    def archive(self, source, *, output=None, error=None):
        target, component, stage, receipt = source
        args = ["--target", target, "--component", component, "--stage", stage, "--receipt", receipt]
        if output is not None:
            args += ["--write-zip-to", output]
        return self.cli("archive_candidate.py", *args, error=error)[0]

    def assert_zip(self, report, source, output, expected_modes):
        target, component, stage, receipt = source
        info = report["archive"]
        filename = f"VoxGleam-{baseline.VERSION}-{target}-{component}.zip"
        self.assertEqual(info["mode"], "local_candidate_written")
        self.assertEqual(info["name"], filename)
        self.assertEqual(info["format"], "ZIP32")
        self.assertEqual(info["compression"], "stored")
        self.assertIs(info["entriesReopenedAndVerified"], True)
        self.assertEqual(report["stageReceiptSHA256"], digest(receipt.read_bytes()))
        for key in ("publisherTrust", "notarization", "nativeSmoke"):
            self.assertEqual(report[key], "not_verified")
        self.assertEqual(report["publicBeta"], "not_authorized")
        self.assertEqual(report["vst3"], "not_included")
        self.assertEqual({p.name for p in output.iterdir()}, {filename})
        path = output / filename
        full = path.read_bytes()
        self.assertEqual(info["sha256"], digest(full))
        self.assertEqual(info["size"], len(full))
        entry_names = sorted(expected_modes)
        self.assertEqual([member["path"] for member in report["members"]], entry_names)
        with zipfile.ZipFile(path) as opened:
            self.assertEqual(opened.namelist(), entry_names)
            self.assertIsNone(opened.testzip())
            self.assertEqual(opened.comment, b"")
            for entry, member in zip(opened.infolist(), report["members"]):
                expected_mode = expected_modes[entry.filename]
                original = (stage / entry.filename).read_bytes()
                self.assertEqual(opened.read(entry), original)
                self.assertEqual(member["size"], len(original))
                self.assertEqual(member["sha256"], digest(original))
                self.assertEqual(member["mode"], f"{expected_mode:04o}")
                self.assertEqual(entry.date_time, (1980, 1, 1, 0, 0, 0))
                self.assertEqual(entry.create_system, 3)
                self.assertEqual(entry.external_attr >> 16, stat.S_IFREG | expected_mode)
                self.assertEqual(entry.compress_type, zipfile.ZIP_STORED)
                self.assertEqual(entry.extra, b"")
                self.assertEqual(entry.comment, b"")
        return full

    def test_dry_run_has_no_zip_and_keeps_windows_profiles_separate(self):
        for component in WIN_NAMES:
            with self.subTest(component=component):
                source = self.windows(component)
                before = {p.relative_to(self.temp).as_posix(): p.read_bytes()
                          for p in self.temp.rglob("*") if p.is_file()}
                report = self.archive(source)
                self.assertEqual(report["archive"]["mode"], "dry_run")
                self.assertIsNone(report["archive"]["sha256"])
                self.assertIsNone(report["archive"]["size"])
                self.assertIs(report["archive"]["entriesReopenedAndVerified"], False)
                names = {member["path"] for member in report["members"]}
                self.assertEqual(names, DOCS | {WIN_NAMES[component], win_fixture.METER})
                self.assertEqual({p.relative_to(self.temp).as_posix(): p.read_bytes()
                                  for p in self.temp.rglob("*") if p.is_file()}, before)
                self.assertFalse(list(self.temp.rglob("*.zip")))

    def test_opt_in_exact_zip_deterministic_after_moving_and_touching_stage(self):
        for component in WIN_NAMES:
            with self.subTest(component=component):
                source = self.windows(component)
                first, second = self.temp / (component + "-one"), self.temp / (component + "-two")
                first.mkdir()
                second.mkdir()
                modes = {name: 0o644 for name in DOCS | {WIN_NAMES[component], win_fixture.METER}}
                first_bytes = self.assert_zip(self.archive(source, output=first), source, first, modes)
                target, name, stage, receipt = source
                moved = stage.rename(self.temp / (component + "-renamed-source"))
                for f in moved.iterdir():
                    os.utime(f, (978307200, 978307200))  # Only fixture metadata changes.
                new_source = (target, name, moved, receipt)
                second_bytes = self.assert_zip(self.archive(new_source, output=second), new_source, second, modes)
                self.assertEqual(first_bytes, second_bytes)

    def test_external_runtime_diagnostic_receipt_cannot_make_standard_zip(self):
        output = self.temp / "out"
        output.mkdir()
        for component, role, field, dll in (
            ("desktop", "desktop", "normal", b"MSVCP140_ATOMIC_WAIT.dll"),
            ("cli", "dll", "delayed", b"VCRUNTIME140_1.dll"),
        ):
            with self.subTest(component=component, role=role):
                source = self.windows(component)
                _, _, stage, receipt = source
                binary = stage / (win_fixture.METER if role == "dll" else WIN_NAMES[component])
                binary.write_bytes(win_fixture.staged_pe(role, **{field: dll}))
                name = dll.decode().lower()
                self.write_windows_receipt(source, error="vc_runtime_prerequisite_not_declared:" + name)
                diagnostic = self.write_windows_receipt(source, allow_vc=True)
                self.assertEqual(diagnostic["dependencyPolicy"]["externalVCRuntimePrerequisiteDLLs"], [name])
                kept = receipt.read_bytes()
                for destination in (None, output):
                    self.archive(source, output=destination, error="windows_portable_requires_no_external_vc_runtime")
                self.assertEqual(receipt.read_bytes(), kept)
                diagnostic["dependencyPolicy"].update(externalVCRuntimePrerequisiteDLLs=[], portability="unchecked")
                receipt.write_text(json.dumps(diagnostic), encoding="utf-8")
                self.archive(source, output=output, error="vc_runtime_prerequisite_not_declared:" + name)
                self.assertEqual(list(output.iterdir()), [])

    def test_fails_closed_on_changed_content_or_receipt(self):
        source = self.windows()
        _, _, stage, receipt = source
        output = self.temp / "empty"
        output.mkdir()
        gui = stage / WIN_NAMES["desktop"]
        original = gui.read_bytes()
        gui.write_bytes(original[:-1] + b"x")
        self.archive(source, output=output, error="artifact_digest_mismatch:" + gui.name)
        self.assertEqual(list(output.iterdir()), [])
        gui.write_bytes(original)
        official = receipt.read_bytes()
        changed = json.loads(official)
        changed["publisherTrust"] = "fake"
        receipt.write_text(json.dumps(changed), encoding="utf-8")
        self.archive(source, output=output, error="candidate_receipt_mismatch")
        self.assertEqual(list(output.iterdir()), [])
        receipt.write_bytes(official)
        self.archive(source, output=stage, error="path_inside_stage")
        self.assertEqual({p.name for p in stage.iterdir()}, DOCS | {gui.name, win_fixture.METER})

    def test_occupied_file_or_directory_is_not_replaced(self):
        source = self.windows()
        output = self.temp / "out"
        output.mkdir()
        occupied = output / self.archive(source)["archive"]["name"]
        occupied.write_bytes(b"existing output")
        self.archive(source, output=output, error="archive_destination_exists")
        self.assertEqual(occupied.read_bytes(), b"existing output")
        occupied.unlink()
        occupied.mkdir()
        marker = occupied / "sentinel.txt"
        marker.write_bytes(b"existing directory content")
        self.archive(source, output=output, error="archive_destination_exists")
        self.assertEqual(marker.read_bytes(), b"existing directory content")

    @unittest.skipUnless(os.name == "posix", "requires symlinks")
    def test_occupied_dangling_link_does_not_follow_target(self):
        source = self.windows()
        output = self.temp / "out"
        output.mkdir()
        occupied = output / self.archive(source)["archive"]["name"]
        missing = self.temp / "must-not-create"
        occupied.symlink_to(missing)
        self.archive(source, output=output, error="archive_destination_exists")
        self.assertTrue(occupied.is_symlink())
        self.assertFalse(missing.exists())

    @unittest.skipUnless(os.name == "posix", "requires actual POSIX bundle mode bits")
    def test_mac_normalizes_mode_and_rejects_missing_owner_execute(self):
        source = self.mac()
        _, _, stage, receipt = source
        gui = stage / mac_fixture.GUI
        gui.chmod(0o700)
        output = self.temp / "out"
        output.mkdir()
        expected_modes = dict.fromkeys(json.loads(receipt.read_bytes())["files"], 0o644)
        expected_modes[mac_fixture.GUI] = 0o755
        self.assert_zip(self.archive(source, output=output), source, output, expected_modes)
        gui.chmod(0o644)
        bad = self.temp / "empty"
        bad.mkdir()
        self.archive(source, output=bad, error="macos_not_executable")
        self.assertEqual(list(bad.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
