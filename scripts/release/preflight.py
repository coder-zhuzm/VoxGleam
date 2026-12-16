"""Read-only inventory of a frozen desktop staging tree. Never launches or signs code."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import stat
import struct
import sys

ROOT = Path(__file__).resolve().parents[2]
DOCS = {"LICENSE.txt", "QUICKSTART.txt", "THIRD-PARTY-NOTICES.txt", "VERSION.txt"}
APP = "VoxGleam.app/Contents/"
INFO = APP + "Info.plist"
GUI = APP + "MacOS/VoxGleam"
METER = APP + "Frameworks/libebur128.1.dylib"
CLI = "tools/voxgleam-cli.exe"
CLI_METER = "tools/ebur128.dll"
MB = 1024 * 1024


class Rejected(Exception):
    pass


def require(condition, reason):
    if not condition:
        raise Rejected(reason)


def contract():
    cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    version = re.findall(r"(?m)^project\(VoxGleam\s+VERSION\s+(\d+\.\d+\.\d+)\s", cmake)
    ps = (ROOT / "scripts/windows-desktop-cleanroom.ps1").read_text(encoding="utf-8")
    pins = re.findall(r"(?m)^Check-Pin \$(Juce|Ebur128) '([a-f0-9]{40})'$", ps)
    require(len(version) == 1 and len(pins) == 2 and len(dict(pins)) == 2, "source_contract")
    return version[0], dict(pins)


def inspect_pe(data, total, role):
    # Bounded PE32+ header/role check only. No loader or trust validation.
    require(len(data) >= 64 and data[:2] == b"MZ", "bad_pe")
    offset = struct.unpack_from("<I", data, 60)[0]
    require(64 <= offset <= len(data) - 24 and data[offset:offset+4] == b"PE\0\0", "bad_pe")
    machine, sections, _, _, _, length, flags = struct.unpack_from("<HHIIIHH", data, offset+4)
    opt = offset + 24
    require(machine == 0x8664 and 1 <= sections <= 96 and length >= 112
            and opt + length + 40 * sections <= len(data)
            and struct.unpack_from("<H", data, opt)[0] == 0x20B, "not_pe_x64")
    subsystem = struct.unpack_from("<H", data, opt + 68)[0]
    require(flags & 2 and bool(flags & 0x2000) == (role == "meter")
            and (role == "meter" or subsystem == (2 if role == "desktop" else 3)), "pe_role")
    count = struct.unpack_from("<I", data, opt + 108)[0]
    require(112 + 8 * count <= length, "pe_directory")
    start, size = struct.unpack_from("<II", data, opt+144) if count > 4 else (0, 0)
    require(not (start or size) or (start and size >= 8 and start + size <= total), "pe_cert_span")
    return {"format": "PE32+ x64", "embeddedSignatureRecord": bool(size)}


def inspect_mach(data, total, role):
    require(len(data) >= 32, "bad_mach")
    magic, cpu, subtype, kind, count, size = struct.unpack_from("<6I", data)
    require(magic == 0xFEEDFACF and cpu == 0x0100000C and (subtype & 0xFFFFFF) == 0,
            "not_thin_arm64")
    require(kind == (6 if role == "meter" else 2), "mach_role")
    require(0 < count <= 4096 and 32 + size <= len(data), "mach_commands")
    pos, signature, minimum = 32, False, None
    for _ in range(count):
        require(pos + 8 <= 32 + size, "mach_commands")
        cmd, length = struct.unpack_from("<II", data, pos)
        require(length >= 8 and length % 8 == 0 and pos+length <= 32+size, "mach_commands")
        if cmd == 0x32:  # LC_BUILD_VERSION
            require(length >= 24 and minimum is None, "mach_version")
            platform, minimum = struct.unpack_from("<II", data, pos+8)
            require(platform == 1 and 0 < minimum <= 27 << 16, "macos_27_required")
        if cmd == 0x1D:  # LC_CODE_SIGNATURE: can be ad hoc, invalid, or untrusted.
            require(length == 16 and not signature, "mach_signature_span")
            offset, n = struct.unpack_from("<II", data, pos+8)
            require(offset >= 32 + size and n and offset+n <= total, "mach_signature_span")
            signature = True
        pos += length
    require(pos == 32 + size and minimum is not None, "mach_version")
    return {"format": "Mach-O arm64", "embeddedSignatureRecord": signature,
            "minimumMacOS": f"{minimum >> 16}.{minimum >> 8 & 255}.{minimum & 255}"}


def safe_stat(path):
    s = path.lstat()
    require(not stat.S_ISLNK(s.st_mode)
            and not getattr(s, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT,
            "linked_entry")
    return s


def inventory(root, allowed):
    dirs = {str(p.as_posix()) for item in allowed for p in Path(item).parents}
    require(stat.S_ISDIR(safe_stat(root).st_mode), "stage_directory")
    pending, found = [root], {}
    while pending:
        for path in pending.pop().iterdir():
            relative = path.relative_to(root).as_posix()
            s = safe_stat(path)
            if stat.S_ISDIR(s.st_mode):
                require(relative in dirs, "unexpected_directory")
                pending.append(path)
            else:
                require(stat.S_ISREG(s.st_mode) and s.st_nlink == 1, "not_private_file")
                require(relative in allowed, "unexpected_file")
                require(0 < s.st_size <= 512 * MB, "file_size")
                found[relative] = s
    return found


def snapshot(path, before):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        first = stream.read(MB)
        digest.update(first)
        while chunk := stream.read(MB):
            digest.update(chunk)
        require(stream.tell() == before.st_size, "file_changed")
    after = safe_stat(path)
    require((before.st_dev, before.st_ino, before.st_mtime_ns, before.st_size)
            == (after.st_dev, after.st_ino, after.st_mtime_ns, after.st_size), "file_changed")
    return first, digest.hexdigest()


def check(stage, target, commit):
    require(re.fullmatch("[0-9a-f]{40}", commit), "bad_commit")
    version, pins = contract()
    win = target == "windows-x64"
    if win:
        binaries = {"VoxGleam.exe": "desktop", "ebur128.dll": "meter",
                    CLI: "cli", CLI_METER: "meter"}
        required = DOCS | {"VoxGleam.exe", "ebur128.dll"}
        allowed = DOCS | set(binaries)
    else:
        binaries = {GUI: "desktop", METER: "meter"}
        required = DOCS | {GUI, METER, INFO}
        allowed = required | {APP + name for name in (
            "PkgInfo", "Resources/Icon.icns", "Resources/RecentFilesMenuTemplate.nib",
            "_CodeSignature/CodeResources")}
    found = inventory(stage, allowed)
    require(required <= found.keys(), "missing:" + ",".join(sorted(required - found.keys())))
    require((CLI in found) == (CLI_METER in found), "cli_requires_private_meter")
    entries = {}
    for name, s in sorted(found.items()):
        data, sha = snapshot(stage / name, s)
        record = {"size": s.st_size, "sha256": sha}
        entries[name] = record
        if name == GUI and os.name != "posix":
            record["ownerExecutable"] = "unchecked"
        if name in binaries:
            if not win and name == GUI and os.name == "posix":
                require(s.st_mode & stat.S_IXUSR, "macos_not_executable")
                record["ownerExecutable"] = True
            inspect = inspect_pe if win else inspect_mach
            record.update(inspect(data, s.st_size, binaries[name]))
            record["role"] = binaries[name]
        elif name in DOCS:
            require(s.st_size <= MB and b"\0" not in data, "invalid_document")
            text = data.decode("utf-8-sig").strip()
            require(text, "empty_document")
            if name == "VERSION.txt":
                require(text == version, "source_version_mismatch")
        elif name == INFO:
            require(s.st_size <= MB, "invalid_plist")
            try:
                plist = plistlib.loads(data)
            except Exception:
                raise Rejected("invalid_plist") from None
            require(isinstance(plist, dict) and plist.get("CFBundleExecutable") == "VoxGleam"
                    and plist.get("CFBundleIdentifier") == "app.voxgleam.desktop"
                    and plist.get("CFBundlePackageType") == "APPL"
                    and plist.get("CFBundleShortVersionString") == version, "bundle_identity")
    if CLI in entries:
        require(entries[CLI_METER]["sha256"] == entries["ebur128.dll"]["sha256"],
                "different_cli_meter")
    return {"schema": 1, "target": target, "sourceCommitClaim": commit,
            "projectVersion": version, "expectedDependencyCommits": pins,
            "desktop": "header_checked", "cli": "header_checked" if CLI in found else "not_included",
            "vst3": "not_included", "files": entries, "staticChecks": "passed",
            "unchecked": ["binary_build_provenance", "release_configuration", "dependency_resolution",
                          "meter_abi", "license_clearance", "signature_trust", "native_smoke",
                          "hardware", "public_beta"],
            "distribution": "blocked"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", type=Path, required=True)
    parser.add_argument("--target", required=True, choices=("windows-x64", "macos27-arm64"))
    parser.add_argument("--source-commit", required=True)
    parser.add_argument("--verify", type=Path, help="Compare against a separate trusted receipt")
    args = parser.parse_args()
    try:
        result = check(args.stage, args.target, args.source_commit)
        receipt = json.dumps(result, sort_keys=True, indent=2)
        if args.verify:
            f = safe_stat(args.verify)
            require(stat.S_ISREG(f.st_mode) and f.st_size <= MB, "receipt_file")
            require(args.verify.read_text(encoding="utf-8-sig").rstrip("\n") == receipt,
                    "receipt_mismatch")
        print(receipt)
        return 0
    except (Rejected, OSError, UnicodeError, ValueError) as exc:
        error = str(exc) if isinstance(exc, Rejected) else "unreadable_or_invalid"
        print(json.dumps({"error": error, "distribution": "blocked"}), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
