"""D5 local generator tests: no real installed package or executable data."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts" / "release" / "d5_install_manifest.py"
SOURCE, BUILD, VERSION = "3" * 40, "b" * 64, "0.1.0"
WIN, MAC = "windows-x64", "macos27-arm64"
GOLDEN = {WIN: "13806435a44675e800f0c15563b6a07127d44dfe1c14d559d11c7f77ab705f74",
          MAC: "38a38b3c7e0eb392c51baa6c12f491002bc30cc7308431f523f4ead74ff0de9e"}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def put(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


class Stage:
    def __init__(self, case, target):
        tmp = tempfile.TemporaryDirectory()
        case.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name).resolve()
        self.root = self.home / "controlled-build"
        self.review = self.home / "independent" / "review.json"
        self.target = target
        if target == WIN:
            self.bundle = self.root / "plugins" / "VoxGleam.vst3"
            self.worker = self.root / "tools" / "voxgleam-vst3-scan-worker.exe"
            self.files = {"binary": (self.bundle / "Contents/x86_64-win/VoxGleam.vst3", b"abc")}
        else:
            contents = self.root / "VoxGleam.app/Contents"
            self.bundle = contents / "PlugIns/VoxGleam.vst3"
            self.worker = contents / "Helpers/voxgleam-vst3-scan-worker"
            self.files = {"binary": (self.bundle / "Contents/MacOS/VoxGleam", b"abc"),
                          "plist": (self.bundle / "Contents/Info.plist", b"def"),
                          "code-resources": (self.bundle / "Contents/_CodeSignature/CodeResources", b"ghi")}
        for file, content in self.files.values():
            put(file, content)
        put(self.worker, b"jkl")
        anchor = lambda raw: {"build": BUILD, "size": len(raw), "sha256": sha(raw)}
        self.approved = {"schema": 1, "kind": "voxgleam-reviewed-d5-build",
                         "target": target, "version": VERSION, "source": SOURCE, "build": BUILD,
                         "parts": {role: anchor(raw) for role, (_, raw) in self.files.items()},
                         "worker": anchor(b"jkl")}
        self.seal()

    def seal(self):
        raw = json.dumps(self.approved, sort_keys=True).encode()
        put(self.review, raw)
        self.digest = sha(raw)

    def invoke(self, **overrides):
        args = {"build-root": self.root, "review": self.review, "review-sha256": self.digest,
                "target": self.target, "version": VERSION, "source": SOURCE, "build": BUILD}
        args.update(overrides)
        cmd = [sys.executable, "-B", os.fspath(SCRIPT)]
        for key, value in args.items():
            cmd.extend((f"--{key}", os.fspath(value)))
        return subprocess.run(cmd, capture_output=True, timeout=10)


class Generator(unittest.TestCase):
    def refused(self, result, reason=None):
        self.assertNotEqual(result.returncode, 0, result)
        self.assertEqual(result.stdout, b"", result)
        self.assertNotIn(b"manifestSha256=", result.stderr, result)
        if reason:
            self.assertIn(reason, result.stderr, result)

    def success(self, stage):
        out = stage.invoke()
        self.assertEqual(out.returncode, 0, out)
        self.assertTrue(out.stdout.startswith(b"VGINSTALL1\n"))
        self.assertNotIn(b"\r", out.stdout)
        self.assertTrue(out.stdout.endswith(b"\n"))
        self.assertEqual(sha(out.stdout), GOLDEN[stage.target])
        self.assertEqual(out.stderr.splitlines(), [b"manifestSha256=" + GOLDEN[stage.target].encode()])
        return out.stdout

    def test_fixed_profiles_read_only_and_deterministic(self):
        for target in (WIN, MAC):
            with self.subTest(target=target):
                stage = Stage(self, target)
                other = stage.root / "outside-bundle" / "unrelated.bin"
                put(other, b"not part of the roster")
                before = {p.relative_to(stage.home): p.read_bytes()
                          for p in stage.home.rglob("*") if p.is_file()}
                self.assertEqual(self.success(stage), self.success(stage))
                self.assertEqual(before, {p.relative_to(stage.home): p.read_bytes()
                                          for p in stage.home.rglob("*") if p.is_file()})

    def test_independent_inputs_and_review_root(self):
        stage = Stage(self, WIN)
        self.refused(stage.invoke(**{"review-sha256": "a"*64}), b"review_digest_mismatch")
        self.refused(stage.invoke(version="0.1.1"), b"review_identity_mismatch")
        self.refused(stage.invoke(source="4"*40), b"review_identity_mismatch")
        self.refused(stage.invoke(build="c"*64), b"review_identity_mismatch")
        self.refused(stage.invoke(target=MAC), b"review_identity_mismatch")
        in_root = stage.root / "embedded-review.json"
        put(in_root, stage.review.read_bytes())
        self.refused(stage.invoke(review=in_root), b"review_must_be_outside_build")
        self.refused(stage.invoke(**{"build-root": Path("controlled-build")}), b"explicit_absolute_path_required")

    def test_mixed_worker_or_part_build_even_with_matches(self):
        stage = Stage(self, MAC)
        for artifact in (stage.approved["worker"], stage.approved["parts"]["code-resources"]):
            artifact["build"] = "c" * 64
            stage.seal()
            self.refused(stage.invoke(), b"mixed_reviewed_build")
            artifact["build"] = BUILD

    def test_bad_review_fields_not_paths_or_approvals(self):
        stage = Stage(self, MAC)
        for unknown, value in (("execute", True), ("workerPath", "../worker"), ("approved", True)):
            stage.approved[unknown] = value
            stage.seal()
            self.refused(stage.invoke(), b"unsupported_review_record")
            del stage.approved[unknown]
        stage.approved["parts"]["binary"]["path"] = "/tmp/elsewhere"
        stage.seal()
        self.refused(stage.invoke(), b"invalid_reviewed_member")
        del stage.approved["parts"]["binary"]["path"]
        stage.seal()
        dup = b'{"schema":1,' + stage.review.read_bytes()[1:]
        put(stage.review, dup)
        self.refused(stage.invoke(**{"review-sha256": sha(dup)}), b"duplicate_review_field")

    def test_substituted_contents_and_no_worker_fallback(self):
        stage = Stage(self, WIN)
        image = stage.files["binary"][0]
        put(image, b"abd")
        self.refused(stage.invoke(), b"reviewed_member_mismatch")
        put(image, b"abc")
        put(stage.worker, b"jkm")
        self.refused(stage.invoke(), b"reviewed_worker_mismatch")
        stage.worker.unlink()
        put(stage.root / "wrong-worker.exe", b"jkl")
        self.refused(stage.invoke(), b"unreadable_or_invalid_input")
        stage.approved["worker"]["size"] = True
        stage.seal()
        self.refused(stage.invoke(), b"invalid_reviewed_member")

    def test_bundle_roster(self):
        stage = Stage(self, MAC)
        put(stage.bundle / "Contents/Resources/unknown", b"unlisted")
        self.refused(stage.invoke(), b"unexpected_bundle_entry")
        (stage.bundle / "Contents/Resources/unknown").unlink()
        stage.files["code-resources"][0].unlink()
        self.refused(stage.invoke(), b"missing_reviewed_bundle_member")
        del stage.approved["parts"]["code-resources"]
        stage.seal()
        result = stage.invoke()
        self.assertEqual(result.returncode, 0, result)
        self.assertNotIn(b"part code-resources ", result.stdout)
        stage.files["plist"][0].unlink()
        self.refused(stage.invoke(), b"missing_reviewed_bundle_member")

    def test_root_worker_and_review_symlink_paths(self):
        stage = Stage(self, WIN)
        alias = stage.home / "alias-root"
        try:
            alias.symlink_to(stage.root, target_is_directory=True)
        except OSError as failure:
            self.skipTest(f"cannot create symlinks on test volume: {failure.errno}")
        self.refused(stage.invoke(**{"build-root": alias}), b"linked_entry")
        review_alias = stage.home / "alias-review.json"
        review_alias.symlink_to(stage.review)
        self.refused(stage.invoke(review=review_alias), b"linked_entry")
        worker_copy = stage.home / "worker-copy"
        stage.worker.replace(worker_copy)
        stage.worker.symlink_to(worker_copy)
        self.refused(stage.invoke(), b"linked_entry")

    def test_linked_file_and_nonregular(self):
        stage = Stage(self, WIN)
        try:
            os.link(stage.worker, stage.home / "second-name")
        except OSError as failure:
            self.skipTest(f"cannot create hard links on test volume: {failure.errno}")
        self.refused(stage.invoke(), b"not_a_bounded_private_file")
        (stage.home / "second-name").unlink()
        stage.worker.unlink()
        stage.worker.mkdir()
        self.refused(stage.invoke(), b"not_a_bounded_private_file")

    @unittest.skipUnless(os.environ.get("VG_D5_MANIFEST_READER"), "native C++ reader fixture not supplied")
    def test_real_cpp_reader(self):
        probe = Path(os.environ["VG_D5_MANIFEST_READER"]).resolve(strict=True)
        for target in (WIN, MAC):
            with self.subTest(target=target):
                stage = Stage(self, target)
                generated = self.success(stage)
                argv = [probe, target, VERSION, SOURCE, BUILD, GOLDEN[target]]
                parsed = subprocess.run(argv, input=generated, capture_output=True, timeout=8)
                self.assertEqual(parsed.returncode, 0, parsed)
                self.assertIn(b"PASS C++ reader", parsed.stdout)
                corrupt = generated.replace(b"0.1.0", b"0.1.1", 1)
                rejected = subprocess.run(argv, input=corrupt, capture_output=True, timeout=8)
                self.assertEqual(rejected.returncode, 3, rejected)


if __name__ == "__main__":
    unittest.main()
