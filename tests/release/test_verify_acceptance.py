"""Exercise the download verifier through its CLI with non-runnable stage fixtures."""
import io
import json
import os
import struct
import tarfile
import unittest
import zipfile

import test_archive_candidate as fixture

digest = fixture.digest


def pack(files, commit=None):
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w:gz", pax_headers={"comment": commit} if commit else None) as tar:
        for name, data in files.items():
            item = tarfile.TarInfo(name)
            item.size = len(data)
            tar.addfile(item, io.BytesIO(data))
    return out.getvalue()


def sums(files):
    return "".join(f"{digest(data)}  {name}\n" for name, data in files.items()).encode()


class VerifyAcceptance(unittest.TestCase):
    def setUp(self):
        self.builder = fixture.ArchiveCandidate()
        self.builder.setUp()
        self.addCleanup(self.builder.doCleanups)
        self.root = self.builder.temp / "assets"
        self.root.mkdir()

    def make(self, mac=False):
        candidate = self.builder.mac() if mac else self.builder.windows()
        self.target, _, _, receipt = candidate
        self.record = self.root / "stage-receipt.json"
        self.record.write_bytes(receipt.read_bytes())
        meta = json.loads(self.record.read_bytes())
        self.commit = meta["sourceCommitClaim"]
        report = self.builder.archive(candidate, output=self.root)
        self.binary = (self.root / report["archive"]["name"]).rename(
            self.root / f'VoxGleam-{report["version"]}-{self.target}-{self.commit[:12]}-desktop.zip')
        self.source = self.root / f"VoxGleam-corresponding-source-{self.commit[:12]}.tar.gz"
        self.tree = {f"VoxGleam-{self.commit[:7]}/{name}": b"fixture" for name in
                     ("LICENSE", "CMakeLists.txt", "apps/desktop/main.cpp", "scripts/release/preflight.py")}
        self.proof = "\n".join([self.commit, digest(b"recipe"), *meta["expectedDependencyCommits"].values(),
                                *(x["sha256"] for x in meta["files"].values())]).encode()
        self.make_source()

    def make_source(self, *, git_commit=None, extra=None):
        inner = f"VoxGleam-project-source-{self.commit[:7]}.tar.gz"
        files = {inner: pack(self.tree, git_commit or self.commit), "BUILD-RECIPE.txt": b"recipe",
                 "SOURCE-PROVENANCE.md": self.proof}
        files["SHA256SUMS.txt"] = sums(files)
        for name in ("AGPL-3.0.txt", "Unicode-3.0.txt", "libogg-COPYING.txt"):
            files["license-inputs/" + name] = b"fixture"
        if self.target == "windows-x64":
            files.update({"assemble-windows-licensing.py": b"fixture", "window-smoke.ps1": b"fixture"})
        else:
            files["assemble-mac-licensing.sh"] = b"fixture"
            files = {"./" + name: data for name, data in files.items()}
        files.update(extra or {})
        self.source.write_bytes(pack(files))
        self.refresh()

    def refresh(self):
        self.manifest = self.root / "SHA256SUMS"
        self.manifest.write_bytes(sums({p.name: p.read_bytes() for p in (self.binary, self.source, self.record)}))
        self.anchor = digest(self.manifest.read_bytes())

    def replace_pe(self, name, new_bytes):
        # Rebuild every integrity claim so the reader must inspect PE bytes,
        # not rely on either the receipt or the independent checksum anchor.
        with zipfile.ZipFile(self.binary) as original:
            items = [(info, original.read(info)) for info in original.infolist()]
        with zipfile.ZipFile(self.binary, "w") as updated:
            for info, data in items:
                updated.writestr(info, new_bytes if info.filename == name else data)
        receipt = json.loads(self.record.read_bytes())
        receipt["files"][name].update(size=len(new_bytes), sha256=digest(new_bytes))
        self.record.write_text(json.dumps(receipt), encoding="utf-8")
        self.proof = "\n".join([self.commit, digest(b"recipe"), *receipt["expectedDependencyCommits"].values(),
                                *(x["sha256"] for x in receipt["files"].values())]).encode()
        self.make_source()

    def verify(self, error=None, anchor=None):
        return self.builder.cli("verify_acceptance.py", "--target", self.target, "--assets", self.root,
                                "--source-commit", self.commit, "--sums-sha256", anchor or self.anchor,
                                error=error)[0]

    def assert_read_only(self):
        def snapshot():
            return {p.name: (p.stat().st_mtime_ns, p.read_bytes()) for p in self.root.iterdir()}
        before = snapshot()
        result = self.verify()
        self.assertEqual(result["assetsSHA256"][self.binary.name], digest(self.binary.read_bytes()))
        self.assertEqual(result["nativeSmoke"], "not_verified")
        self.assertEqual(result["publisherTrust"], "not_verified")
        self.assertEqual(before, snapshot())

    def test_windows_four_files_no_extract_no_launch(self):
        self.make()
        self.assert_read_only()
        report = self.verify()
        self.assertEqual(report["windowsStaticImportsAndDelayImports"], "checked")
        self.assertEqual(report["externalVCRuntimePrerequisiteDLLs"], [])

    def test_rehashed_exe_and_meter_reject_undeclared_normal_and_delayed_vc_imports(self):
        self.make()
        pe = fixture.win_fixture.staged_pe
        members = {"VoxGleam.exe": "desktop", "ebur128.dll": "dll"}
        for name, role in members.items():
            for field in ("normal", "delayed"):
                for dll in (b"MSVCP140_ATOMIC_WAIT.dll", b"VCRUNTIME140_1.dll"):
                    with self.subTest(member=name, field=field, dll=dll):
                        self.replace_pe(name, pe(role, **{field: dll}))
                        self.verify("vc_runtime_prerequisite_not_declared:" + dll.decode().lower())
            self.replace_pe(name, pe(role))
        self.assert_read_only()

    def test_falsely_portable_runtime_receipt_and_false_import_metadata(self):
        self.make()
        original = self.record.read_bytes()
        receipt = json.loads(original)
        receipt["dependencyPolicy"]["externalVCRuntimePrerequisiteDLLs"] = ["vcruntime140_1.dll"]
        self.record.write_text(json.dumps(receipt), encoding="utf-8")
        self.refresh()
        self.verify("windows_portable_requires_no_external_vc_runtime")
        self.record.write_bytes(original)
        self.replace_pe("VoxGleam.exe", fixture.win_fixture.staged_pe("desktop", normal=b"USER32.DLL"))
        self.verify("binary_receipt_mismatch")

    @unittest.skipUnless(os.name == "posix", "fixture creation needs POSIX bundle mode bits")
    def test_mac_and_lost_execute_permission(self):
        self.make(mac=True)
        self.assert_read_only()
        with zipfile.ZipFile(self.binary) as original:
            items = [(info, original.read(info)) for info in original.infolist()]
        with zipfile.ZipFile(self.binary, "w") as updated:
            for info, data in items:
                info.external_attr &= ~(0o111 << 16)
                updated.writestr(info, data)
        self.refresh()
        self.verify("archive_member_metadata_mismatch")

    def test_checksum_anchor_and_exact_inventory(self):
        self.make()
        self.verify("checksum_anchor_mismatch", "0" * 64)
        self.manifest.write_bytes(self.manifest.read_bytes() + b"0" * 64 + b"  ../other\n")
        self.verify("checksum_inventory_mismatch", digest(self.manifest.read_bytes()))
        self.refresh()
        self.source.write_bytes(b"incomplete")
        self.verify("checksum_inventory_mismatch")
        self.source.unlink()
        self.verify("incomplete_or_invalid_download_set")

    def test_rehashed_wrong_binary_architecture(self):
        self.make()
        with zipfile.ZipFile(self.binary) as original:
            items = [(info, original.read(info)) for info in original.infolist()]
        receipt = json.loads(self.record.read_bytes())
        with zipfile.ZipFile(self.binary, "w") as updated:
            for info, data in items:
                if info.filename == "VoxGleam.exe":
                    data = bytearray(data)
                    offset = struct.unpack_from("<I", data, 60)[0]
                    struct.pack_into("<H", data, offset + 4, 0xAA64)  # arm64, not x64
                    receipt["files"][info.filename]["sha256"] = digest(data)
                updated.writestr(info, data)
        self.record.write_text(json.dumps(receipt), encoding="utf-8")
        self.refresh()
        self.verify("not_pe_x64")

    def test_same_short_id_but_different_source(self):
        self.make()
        wrong = self.commit[:12] + "f" * 28
        self.make_source(git_commit=wrong)
        self.verify("source_git_commit_mismatch")
        self.make_source()
        self.commit = wrong
        self.verify("release_identity_mismatch")

    def test_linked_or_extra_file_is_not_part_of_a_frozen_download(self):
        self.make()
        extra = self.root / "other.txt"
        extra.write_bytes(b"fixture")
        self.verify("unexpected_file")
        extra.unlink()
        if os.name == "posix":
            real = self.source.rename(self.root.parent / "outside.tar.gz")
            self.source.symlink_to(real)
            self.verify("linked_entry")

    def test_inner_provenance_and_archive_boundaries(self):
        self.make()
        self.make_source(extra={"../outside": b"fixture"})
        self.verify("invalid_source_path")
        self.assertFalse((self.root.parent / "outside").exists())
        self.make_source(extra={"SHA256SUMS.txt": b"missing"})
        self.verify("checksum_inventory_mismatch")
        self.proof = b"unrelated release"
        self.make_source()
        self.verify("source_provenance_mismatch")


if __name__ == "__main__":
    unittest.main()
