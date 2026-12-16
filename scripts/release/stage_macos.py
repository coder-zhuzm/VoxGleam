"""Stage and verify a local arm64 desktop bundle, without touching inputs or launching code."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import struct
import sys

# Import the D8 file rules without writing into the source checkout.
sys.dont_write_bytecode = True
import preflight as pf

INSTALL_NAME = "@loader_path/../Frameworks/libebur128.1.dylib"
OPTIONAL = {pf.APP + name for name in ("PkgInfo", "Resources/Icon.icns",
                                     "Resources/RecentFilesMenuTemplate.nib")}
SOURCE = pf.DOCS | {pf.GUI, pf.INFO}
LC_LOAD_DYLIB, LC_ID_DYLIB, LC_LOAD_DYLINKER = 0xC, 0xD, 0xE
OTHER_LIBRARY_LOADS = {0x80000018, 0x8000001F, 0x20, 0x80000023}
DENIED = {0x6, 0x7, 0xF, 0x10, 0x27, 0x8000001C}
METER_VERSIONS = (0x10206, 0x10000)


def command_name(cmd, minimum):
    offset = struct.unpack_from("<I", cmd, 8)[0]
    pf.require(minimum <= offset < len(cmd), "mach_path_field")
    value, separator, tail = cmd[offset:].partition(b"\0")
    pf.require(bool(value and separator) and not any(tail), "mach_path_field")
    return value.decode("ascii")


def is_os_library(name):
    # Apple's public OS paths are permitted; never copy them into the bundle.
    parts = name[1:].split("/")
    return (name.startswith(("/usr/lib/", "/System/Library/Frameworks/"))
            and all(re.fullmatch(r"[a-zA-Z0-9_+.\-]+", part)
                    and part not in (".", "..") for part in parts)
            and not name.rsplit("/", 1)[-1].lower().startswith(("ebur128", "libebur128")))


def path_policy(data, size, role):
    metadata = pf.inspect_mach(data, size, role)
    flags = struct.unpack_from("<I", data, 24)[0]
    pf.require(flags & 0x84 == 0x84, "mach_two_level_dynamic_link")
    count = struct.unpack_from("<I", data, 16)[0]
    cursor, bundle_count, id_count, loaders, system = 32, 0, 0, 0, False
    for _ in range(count):
        kind, length = struct.unpack_from("<II", data, cursor)
        cmd = data[cursor:cursor + length]
        cursor += length
        pf.require(kind not in DENIED, "mach_search_or_environment_command")
        if kind == LC_LOAD_DYLINKER:
            pf.require(role == "desktop" and not loaders and length >= 16
                       and command_name(cmd, 12) == "/usr/lib/dyld", "mach_dynamic_loader")
            loaders += 1
        if kind in OTHER_LIBRARY_LOADS | {LC_LOAD_DYLIB, LC_ID_DYLIB}:
            pf.require(length >= 24, "mach_path_field")
            name = command_name(cmd, 24)
            versions = struct.unpack_from("<II", cmd, 16)
            if kind == LC_ID_DYLIB:
                pf.require(role == "meter" and name == INSTALL_NAME
                           and versions == METER_VERSIONS, "meter_install_id")
                id_count += 1
            elif name == INSTALL_NAME:
                pf.require(role == "desktop" and kind == LC_LOAD_DYLIB
                           and versions == METER_VERSIONS, "meter_strong_local_load")
                bundle_count += 1
            else:
                pf.require(is_os_library(name), "non_bundle_dependency")
                if name == "/usr/lib/libSystem.B.dylib" and kind == LC_LOAD_DYLIB:
                    system = True
    pf.require(system, "missing_libsystem")
    if role == "desktop":
        pf.require(bundle_count == 1 and loaders == 1, "desktop_meter_load_command")
    else:
        pf.require(id_count == 1, "meter_install_id")
    return metadata


def expected_meter(commit, sha):
    pf.require(commit == pf.contract()[1]["Ebur128"], "meter_pin_mismatch")
    pf.require(re.fullmatch("[0-9a-f]{64}", sha), "bad_meter_digest")


def input_file(path):
    s = pf.safe_stat(path)
    pf.require(stat.S_ISREG(s.st_mode) and s.st_nlink == 1, "not_private_file")
    pf.require(0 < s.st_size <= 512 * pf.MB, "file_size")
    return s


def binary(path, s, role):
    data, sha = pf.snapshot(path, s)
    return path_policy(data, s.st_size, role), sha


def read_bundle(stage, commit, meter_commit, sha):
    # Reuse D8's existing metadata and complete inventory checks.
    receipt = pf.check(stage, "macos27-arm64", commit)
    pf.require(not (stage / (pf.APP + "_CodeSignature")).exists(), "signed_bundle_not_supported")
    for path, role in ((pf.GUI, "desktop"), (pf.METER, "meter")):
        _, digest = binary(stage / path, input_file(stage / path), role)
        pf.require(receipt["files"][path]["sha256"] == digest, "file_changed")
    pf.require(receipt["files"][pf.METER]["sha256"] == sha, "meter_digest_mismatch")
    receipt["macBundlePolicy"] = {
        "meterLoadPath": INSTALL_NAME,
        "meterSourceCommitClaim": meter_commit,
        "meterDigestMatchesExpected": True,
        "dependencyPaths": "checked",
        "runtimeResolution": "unchecked",
    }
    return receipt


def copy_regular(source, destination, s, mode, expected=None):
    destination.parent.mkdir(parents=True, exist_ok=True)
    sha = hashlib.sha256()
    total = 0
    with source.open("rb") as inp, destination.open("xb") as out:
        while chunk := inp.read(pf.MB):
            total += len(chunk)
            pf.require(total <= s.st_size, "file_changed")
            sha.update(chunk)
            out.write(chunk)
    after = pf.safe_stat(source)
    pf.require((s.st_dev, s.st_ino, s.st_size, s.st_mtime_ns)
               == (after.st_dev, after.st_ino, total, after.st_mtime_ns)
               and after.st_size == total, "file_changed")
    pf.require(expected is None or expected == sha.hexdigest(), "file_changed")
    destination.chmod(mode)


def new_stage(source, meter, output, commit, meter_commit, sha):
    pf.require(os.name == "posix", "staging_requires_posix_file_modes")
    pf.require(re.fullmatch("[0-9a-f]{40}", commit), "bad_commit")
    found = pf.inventory(source, SOURCE | OPTIONAL)
    pf.require(SOURCE <= found.keys(), "source_bundle_or_docs_missing")
    meter_stat = input_file(meter)
    _, meter_digest = binary(meter, meter_stat, "meter")
    pf.require(sha == meter_digest, "meter_digest_mismatch")
    pf.require(found[pf.GUI].st_mode & stat.S_IXUSR, "macos_not_executable")
    _, app_digest = binary(source / pf.GUI, found[pf.GUI], "desktop")
    source_dir = source.resolve(strict=True)
    output_dir = output.parent.resolve(strict=True) / output.name
    pf.require(output_dir != source_dir and source_dir not in output_dir.parents,
               "stage_inside_input")
    # No overwrite or rename over another path. A post-creation failure leaves
    # an unapproved partial output; its stdout is empty, with no usable receipt.
    output_dir.mkdir(mode=0o700)
    for name, source_stat in sorted(found.items()):
        copy_regular(source / name, output_dir / name, source_stat,
                     0o755 if name == pf.GUI else 0o644, app_digest if name == pf.GUI else None)
    copy_regular(meter, output_dir / pf.METER, meter_stat, 0o644, sha)
    return read_bundle(output_dir, commit, meter_commit, sha)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="mode", required=True)
    for mode in ("check-meter", "stage", "verify"):
        command = sub.add_parser(mode)
        command.add_argument("--meter-commit", required=True)
        command.add_argument("--meter-sha256", required=True)
        if mode != "check-meter":
            command.add_argument("--source-commit", required=True)
        if mode in ("check-meter", "stage"):
            command.add_argument("--meter", type=Path, required=True)
        if mode == "stage":
            command.add_argument("--input", type=Path, required=True, help="Frozen bundle + four D8 docs")
            command.add_argument("--output", type=Path, required=True, help="New sibling staging directory")
        if mode == "verify":
            command.add_argument("--stage", type=Path, required=True)
    args = parser.parse_args()
    try:
        expected_meter(args.meter_commit, args.meter_sha256)
        if args.mode == "check-meter":
            metadata, digest = binary(args.meter, input_file(args.meter), "meter")
            pf.require(digest == args.meter_sha256, "meter_digest_mismatch")
            receipt = {"meter": metadata, "sha256": digest,
                       "meterSourceCommitClaim": args.meter_commit, "distribution": "blocked"}
        elif args.mode == "stage":
            receipt = new_stage(args.input, args.meter, args.output, args.source_commit,
                                args.meter_commit, args.meter_sha256)
        else:
            receipt = read_bundle(args.stage, args.source_commit, args.meter_commit, args.meter_sha256)
        print(json.dumps(receipt, sort_keys=True, indent=2))
        return 0
    except (pf.Rejected, ValueError, OSError, UnicodeError) as exc:
        error = str(exc) if isinstance(exc, pf.Rejected) else "unreadable_or_invalid"
        print(json.dumps({"error": error, "distribution": "blocked"}), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
