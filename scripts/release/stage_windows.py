"""Prepare one independent local Windows x64 staging directory; no install or release."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import stat
import sys

sys.dont_write_bytecode = True
import preflight as pf
import windows_pe_policy as pep

EXES = {"desktop": "VoxGleam.exe", "cli": "voxgleam-cli.exe"}
METER = "ebur128.dll"


def path_state(path):
    s = pf.safe_stat(path)
    pf.require(stat.S_ISREG(s.st_mode) and s.st_nlink == 1, "not_private_file")
    pf.require(0 < s.st_size <= 512 * pf.MB, "file_size")
    return s


def state_key(s):
    return s.st_dev, s.st_ino, s.st_size, s.st_mtime_ns


def scan(paths, profile, source_commit, meter_commit, program_sha, meter_sha, allow_vc):
    version, pins = pf.contract()
    pf.require(re.fullmatch("[0-9a-f]{40}", source_commit), "bad_commit")
    pf.require(meter_commit == pins["Ebur128"], "meter_pin_mismatch")
    for digest in (program_sha, meter_sha):
        pf.require(re.fullmatch("[0-9a-f]{64}", digest), "bad_digest")
    program = EXES[profile]
    expected = pf.DOCS | {program, METER}
    pf.require(expected == paths.keys(), "incomplete_package")
    states, files, vc = {}, {}, set()
    for name in sorted(expected):
        path = paths[name]
        s = states[name] = path_state(path)
        if name in pf.DOCS:
            pf.require(s.st_size <= pf.MB, "invalid_document")
        data, digest = pf.snapshot(path, s)
        record = files[name] = {"size": s.st_size, "sha256": digest}
        if name in pf.DOCS:
            pf.require(b"\0" not in data, "invalid_document")
            text = data.decode("utf-8-sig").strip()
            pf.require(bool(text), "empty_document")
            if name == "VERSION.txt":
                pf.require(text == version, "source_version_mismatch")
        else:
            expected_digest = meter_sha if name == METER else program_sha
            pf.require(expected_digest == digest, "artifact_digest_mismatch:" + name)
            role = "meter" if name == METER else profile
            details, uses_vc = pep.inspect(path, s, role, allow_vc)
            pf.require(state_key(path_state(path)) == state_key(s), "file_changed")
            record.update(details)
            record["role"] = role
            vc.update(uses_vc)
    receipt = {
        "schema": 1,
        "manifestKind": "voxgleam-windows-local-stage",
        "target": "windows-x64",
        "package": profile,
        "sourceCommitClaim": source_commit,
        "projectVersion": version,
        "expectedDependencyCommits": pins,
        "meterSourceCommitClaim": meter_commit,
        "desktop": "static_checked" if profile == "desktop" else "not_included",
        "cli": "static_checked" if profile == "cli" else "not_included",
        "vst3": "not_included",
        "files": files,
        "dependencyPolicy": {
            "staticImportsAndDelayImports": "checked",
            "runtimeSearchAndAvailability": "unchecked",
            "externalVCRuntimePrerequisiteDLLs": sorted(vc),
            "portability": "requires_external_vc_runtime" if vc else "unchecked",
        },
        "unchecked": ["binary_build_provenance", "release_configuration", "meter_abi",
                      "license_clearance", "signature_trust", "native_smoke", "hardware", "public_beta"],
        "distribution": "blocked",
    }
    return receipt, states


def copy_file(source, destination, s, sha):
    digest, total = hashlib.sha256(), 0
    with source.open("rb") as source_stream, destination.open("xb") as dest_stream:
        while block := source_stream.read(pf.MB):
            total += len(block)
            pf.require(total <= s.st_size, "file_changed")
            digest.update(block)
            dest_stream.write(block)
    pf.require(total == s.st_size and state_key(path_state(source)) == state_key(s)
               and digest.hexdigest() == sha, "file_changed")


def stage_paths(path, profile):
    mapping = pf.inventory(path, pf.DOCS | {EXES[profile], METER})
    return {name: path / name for name in mapping}


def stage_new(args, check_options):
    docs = pf.inventory(args.docs, pf.DOCS)
    pf.require(pf.DOCS == docs.keys(), "incomplete_docs")
    paths = {name: args.docs / name for name in docs}
    paths.update({EXES[args.package]: args.program, METER: args.meter})
    receipt, states = scan(paths, **check_options)
    docs_root = args.docs.resolve(strict=True)
    output = args.output.parent.resolve(strict=True) / args.output.name
    pf.require(output != docs_root and docs_root not in output.parents, "stage_inside_docs")
    # Exclusive creation on every platform. Never overwrite, even on a later retry.
    output.mkdir(mode=0o700)
    for name in sorted(paths):
        copy_file(paths[name], output / name, states[name], receipt["files"][name]["sha256"])
    staged, _ = scan(stage_paths(output, args.package), **check_options)
    pf.require(receipt == staged, "stage_receipt_mismatch")
    return staged


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="mode", required=True)
    for mode in ("stage", "verify"):
        sub = commands.add_parser(mode)
        sub.add_argument("--package", required=True, choices=tuple(EXES))
        sub.add_argument("--source-commit", required=True)
        sub.add_argument("--program-sha256", required=True)
        sub.add_argument("--meter-commit", required=True)
        sub.add_argument("--meter-sha256", required=True)
        sub.add_argument("--allow-vc-runtime-prerequisite", action="store_true",
                         help="Local diagnostic only: record external x64 VC imports. "
                              "This receipt is not eligible for the standard portable ZIP.")
        if mode == "stage":
            sub.add_argument("--program", required=True, type=Path)
            sub.add_argument("--meter", required=True, type=Path)
            sub.add_argument("--docs", required=True, type=Path)
            sub.add_argument("--output", required=True, type=Path)
        else:
            sub.add_argument("--stage", required=True, type=Path)
    args = parser.parse_args()
    options = {
        "profile": args.package,
        "source_commit": args.source_commit,
        "meter_commit": args.meter_commit,
        "program_sha": args.program_sha256,
        "meter_sha": args.meter_sha256,
        "allow_vc": args.allow_vc_runtime_prerequisite,
    }
    try:
        if args.mode == "stage":
            receipt = stage_new(args, options)
        else:
            receipt, _ = scan(stage_paths(args.stage, args.package), **options)
        print(json.dumps(receipt, indent=2, sort_keys=True))
        return 0
    except (pf.Rejected, OSError, ValueError) as exc:
        reason = str(exc) if isinstance(exc, pf.Rejected) else "unreadable_or_invalid"
        print(json.dumps({"error": reason, "distribution": "blocked"}), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
