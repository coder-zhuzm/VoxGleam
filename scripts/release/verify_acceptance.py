r"""Check one frozen desktop download set offline, without extracting or running it.

From a trusted checkout with the candidate's version and dependency pins:
  python3 -B scripts/release/verify_acceptance.py --assets DIR --target windows-x64 \
      --source-commit FULL_GIT_SHA --sums-sha256 INDEPENDENT_SHA256_OF_SHA256SUMS

DIR is dedicated to the four candidate files. Obtain the checksum-file digest
separately from the build owner, not by hashing the download under review.
This checks consistency, not publisher identity, reproducibility or launch.
"""
import argparse
import gzip
import hashlib
import io
import json
from pathlib import Path, PurePosixPath
import re
import struct
import sys
import tarfile
import zipfile
import zlib

sys.dont_write_bytecode = True
import archive_candidate as archive
import compatibility_manifest as compat
import plan_update as release
import preflight as pf


def check_sums(data, digests):
    # Compare to fixed expected names. Never follow a path from a checksum file.
    pf.require(len(data) <= 4096, "checksum_inventory_mismatch")
    lines = data.replace(b"\r\n", b"\n").removesuffix(b"\n").split(b"\n")
    expected = [f"{digest}  {name}".encode("ascii") for name, digest in digests.items()]
    pf.require(sorted(lines) == sorted(expected), "checksum_inventory_mismatch")


def read_tar(stream, *, project=None):
    # Bound decompression before interpreting tar metadata. Inner tree is only
    # inventoried; the outer envelope contains the small provenance documents.
    limit = 32 * pf.MB if project else 8 * pf.MB
    with gzip.GzipFile(fileobj=stream) as reader:
        payload = reader.read(limit + 1)
    pf.require(len(payload) <= limit, "source_size_limit")
    files, seen = {}, set()
    with tarfile.open(fileobj=io.BytesIO(payload), mode="r:") as tar:
        for member in tar:
            name = member.name.removeprefix("./")
            pf.require(name and name.isprintable() and not name.startswith("/") and "\\" not in name and ":" not in name
                       and ".." not in PurePosixPath(name).parts and PurePosixPath(name).as_posix() == name
                       and name.casefold() not in seen and len(seen) < (4096 if project else 32),
                       "invalid_source_path")
            seen.add(name.casefold())
            if member.isdir():
                pf.require(project or name in (".", "license-inputs"), "invalid_source_path")
                continue
            pf.require(member.type in (tarfile.REGTYPE, tarfile.AREGTYPE) and not member.sparse
                       and name != "." and 0 < member.size <= limit, "invalid_source_member")
            files[name] = None if project else tar.extractfile(member).read()
        if project:
            pf.require(tar.pax_headers.get("comment") == project, "source_git_commit_mismatch")
    return files


def verify_source(path, receipt, program, meter):
    commit = receipt["sourceCommitClaim"]
    inner = f"VoxGleam-project-source-{commit[:7]}.tar.gz"
    with path.open("rb") as stream:
        files = read_tar(stream)
    scripts = ({"assemble-windows-licensing.py", "window-smoke.ps1"}
               if receipt["target"] == "windows-x64" else {"assemble-mac-licensing.sh"})
    licenses = {"license-inputs/" + s for s in ("AGPL-3.0.txt", "Unicode-3.0.txt", "libogg-COPYING.txt")}
    hashed = {inner, "BUILD-RECIPE.txt", "SOURCE-PROVENANCE.md"}
    pf.require(files.keys() == hashed | scripts | licenses | {"SHA256SUMS.txt"}, "source_inventory_mismatch")
    check_sums(files["SHA256SUMS.txt"], {k: hashlib.sha256(files[k]).hexdigest() for k in hashed})
    proof = files["SOURCE-PROVENANCE.md"].decode("utf-8")
    hashes = [receipt["files"][name]["sha256"] for name in
              (program, meter, "LICENSE.txt", "THIRD-PARTY-NOTICES.txt")]
    hashes.append(hashlib.sha256(files["BUILD-RECIPE.txt"]).hexdigest())
    tokens = set(re.findall(r"\b(?:[0-9a-f]{40}|[0-9a-f]{64})\b", proof))
    pf.require({commit, *receipt["expectedDependencyCommits"].values(), *hashes} <= tokens,
               "source_provenance_mismatch")
    tree = read_tar(io.BytesIO(files[inner]), project=commit)
    prefix = f"VoxGleam-{commit[:7]}/"
    pf.require(all(key.startswith(prefix) for key in tree) and all(prefix + name in tree for name in
               ("LICENSE", "CMakeLists.txt", "apps/desktop/main.cpp", "scripts/release/preflight.py")),
               "source_tree_mismatch")


def verify_zip(path, state, receipt, program, meter):
    records = receipt["files"]
    entries = [dict(meta, path=name, mode="0755" if name == pf.GUI else "0644")
               for name, meta in sorted(records.items())]
    compat.zip_envelope(path, state, entries)
    archive.check_archive(path, entries)  # exact members, modes, sizes, CRC and SHA-256
    inspector = pf.inspect_pe if receipt["target"] == "windows-x64" else release.mac.path_policy
    with zipfile.ZipFile(path) as bundle:
        pf.require(bundle.read("VERSION.txt").decode("utf-8-sig").strip() == receipt["projectVersion"],
                   "source_version_mismatch")
        for name, role in ((program, "desktop"), (meter, "meter")):
            with bundle.open(name) as stream:
                header = stream.read(pf.MB)
            record = records[name]
            observed = inspector(header, record["size"], role)
            recorded = {field: record.get(field) for field in observed}
            pf.require(record.get("role") == role and release.canonical(observed) == release.canonical(recorded)
                       and (name != pf.GUI or record.get("ownerExecutable") is True),
                       "binary_receipt_mismatch")


def verify(args):
    commit, target, root = args.source_commit, args.target, args.assets
    pf.require(release.matches(commit, release.COMMIT), "bad_commit")
    version, expected_pins = pf.contract()
    binary = f"VoxGleam-{version}-{target}-{commit[:12]}-desktop.zip"
    source = f"VoxGleam-corresponding-source-{commit[:12]}.tar.gz"
    record, sums = "stage-receipt.json", "SHA256SUMS"
    names = {binary, source, record, sums}
    states = pf.inventory(root, names)
    pf.require(states.keys() == names and states[sums].st_size <= 4096 and states[record].st_size <= pf.MB,
               "incomplete_or_invalid_download_set")
    data, anchor = pf.snapshot(root / sums, states[sums])
    compat.require_sha(anchor, args.sums_sha256, "checksum_anchor_mismatch")
    digests = {name: pf.snapshot(root / name, states[name])[1] for name in names - {sums}}
    check_sums(data, digests)
    receipt, digest = release.load_object(root / record)
    compat.require_sha(digest, digests[record], "receipt_changed")
    program, meter, pins, prerequisites = release.receipt_info(receipt, target, "desktop")
    pf.require(receipt["sourceCommitClaim"] == commit and receipt["projectVersion"] == version
               and pins == expected_pins, "release_identity_mismatch")
    pf.require(all(receipt["files"][name]["size"] <= pf.MB for name in pf.DOCS), "invalid_document")
    verify_zip(root / binary, states[binary], receipt, program, meter)
    verify_source(root / source, receipt, program, meter)
    after = pf.inventory(root, names)
    pf.require(after.keys() == names and all(archive.state_key(after[n]) == archive.state_key(states[n])
               for n in names), "assets_changed")
    return {"schema": 1, "kind": "voxgleam-offline-desktop-acceptance", "target": target,
            "projectVersion": version, "sourceCommitClaim": commit, "checksumFileSHA256": anchor,
            "assetsSHA256": digests, "zipMembersAndBinaryHeaders": "checked",
            "sourceInventoryAndProvenanceReferences": "checked", "externalVCRuntimePrerequisiteDLLs": prerequisites,
            "publisherTrust": "not_verified", "nativeSmoke": "not_verified",
            "buildProvenance": "not_attested", "distribution": "blocked"}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--assets", required=True, type=Path)
    parser.add_argument("--target", required=True, choices=release.TARGETS)
    parser.add_argument("--source-commit", required=True)
    parser.add_argument("--sums-sha256", required=True)
    args = parser.parse_args()
    try:
        print(json.dumps(verify(args), indent=2, sort_keys=True))
        return 0
    except (pf.Rejected, OSError, EOFError, ValueError, RuntimeError, OverflowError, struct.error,
            tarfile.TarError, zipfile.BadZipFile, zlib.error) as error:
        reason = str(error) if isinstance(error, pf.Rejected) else "unreadable_or_invalid"
        print(json.dumps({"error": reason, "distribution": "blocked"}), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
