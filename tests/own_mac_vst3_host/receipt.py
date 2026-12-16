"""Generate receipts for only the explicit Apple Silicon stopped lab targets.

Reads the canonical local CMake artefacts as data. Never dlopen/CFBundleLoad,
invoke a scanner, inspect installed plug-ins, or change registrations.
"""
import hashlib
import os
from pathlib import Path
import plistlib
import re
import stat
import struct
import sys


TARGET_DIR = "VoxGleamMacStoppedFixture_artefacts"
BUNDLE_NAME = "VoxGleam.vst3"
BUNDLE_ID = "local.voxgleam.stoppedfixture"
WORKER_DIR = "factory-bin"
WORKER_NAME = "vg_mac_own_vst3_factory"
CONFIG = re.compile(r"[A-Za-z0-9][A-Za-z0-9_-]{0,31}\Z")
EXECUTABLE = "Contents/MacOS/VoxGleam"
INFO = "Contents/Info.plist"
REQUIRED = {EXECUTABLE, INFO}
OPTIONAL = {"Contents/PkgInfo", "Contents/_CodeSignature/CodeResources"}
ALLOWED_DIRS = {"Contents", "Contents/MacOS", "Contents/Resources", "Contents/_CodeSignature"}
READ_LIMIT = 256 * 1024 * 1024
HEADER = struct.Struct("<IiiIIIII")


def require(verdict, reason):
    if not verdict:
        raise ValueError(reason)


def canonical(arg):
    p = Path(arg)
    require(p.is_absolute() and p.resolve(strict=True) == p,
            "expected absolute non-aliased build artefact")
    return p


def filestamp(info):
    return (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns)


def member(path, kind=None, read_plist=False):
    flags = os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK
    f = os.open(path, flags)
    try:
        with os.fdopen(f, "rb", closefd=False) as stream:
            info = os.fstat(f)
            require(stat.S_ISREG(info.st_mode) and 0 < info.st_size <= READ_LIMIT,
                    "invalid regular bundle member")
            if kind is not None:
                raw = stream.read(HEADER.size)
                require(len(raw) == HEADER.size, "truncated Mach-O header")
                magic, cpu, subtype, mhtype, commands, cmd_bytes, _, _ = HEADER.unpack(raw)
                require(magic == 0xFEEDFACF and cpu == 0x0100000C and subtype in (0, 1)
                        and mhtype == kind and 0 < commands <= cmd_bytes // 8
                        and cmd_bytes <= info.st_size - HEADER.size,
                        "expected a bounded thin arm64 Mach-O member")
                stream.seek(0)
            if read_plist:
                require(info.st_size <= 128 * 1024, "unexpected Info.plist length")
                marks = plistlib.loads(stream.read(info.st_size + 1))
                require(isinstance(marks, dict) and marks.get("CFBundleIdentifier") == BUNDLE_ID
                        and marks.get("CFBundleExecutable") == "VoxGleam",
                        "fixture Info.plist id or executable differs")
                stream.seek(0)
            digest = hashlib.sha256()
            remaining = info.st_size
            while remaining:
                part = stream.read(min(remaining,128 * 1024))
                require(bool(part), "file changed while reading build receipt")
                digest.update(part)
                remaining -= len(part)
            require(stream.read(1) == b"" and filestamp(os.fstat(f)) == filestamp(info),
                    "file changed while reading build receipt")
            return digest.hexdigest(), info.st_size
    finally:
        os.close(f)


def cpp_text(name, text):
    encoded = ",".join(f"static_cast<char>(0x{b:02x})" for b in text.encode("utf-8"))
    return f"inline constexpr char {name}[] = {{{encoded},0}};\n"


def save_header(output, source):
    dest = Path(output)
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_suffix(".hpp.stage")
    tmp.write_text("#pragma once\n#include <cstdint>\nnamespace vgLabBuild {\n"+source+"}\n",
                   encoding="ascii")
    tmp.replace(dest)


def bundle(mode_root, target_bundle, target_exe, receipt):
    root, path, image = map(canonical,(mode_root,target_bundle,target_exe))
    inside = path.relative_to(root).parts
    require(root.name == TARGET_DIR and path.is_dir() and len(inside) in (2, 3)
            and inside[-2:] == ("VST3", BUNDLE_NAME)
            and (len(inside) == 2 or CONFIG.fullmatch(inside[0]))
            and image == path / EXECUTABLE, "not the fixed stopped build-tree VST3 artifact")
    rows = {}
    for entry in path.rglob("*"):
        rel = entry.relative_to(path).as_posix()
        require(not entry.is_symlink(), "symlink in first-party bundle")
        if entry.is_dir():
            require(rel in ALLOWED_DIRS, "unexpected directory in first-party bundle")
        else:
            # In particular, a generated generic moduleinfo.json is not
            # permitted. The exact helper will provide only the scoped UID.
            require(rel in REQUIRED | OPTIONAL, "unexpected first-party bundle member")
            rows[rel] = member(entry, kind=8 if rel == EXECUTABLE else None,read_plist=rel == INFO)
    require(REQUIRED <= rows.keys(), "missing essential first-party bundle member")
    text = cpp_text("bundle",str(path)) + cpp_text("binaryRelative",EXECUTABLE)
    text += cpp_text("binarySha256",rows[EXECUTABLE][0])
    text += cpp_text("plistSha256",rows[INFO][0])
    text += "struct Member { const char* path; const char* sha256; std::uint64_t bytes; };\n"
    text += "inline constexpr Member members[] = {\n"
    for rel,(sha,size) in sorted(rows.items()):
        # All relative names are ASCII fixed above; digest is hex output.
        text += f'    {{"{rel}","{sha}",UINT64_C({size})}},\n'
    save_header(receipt,text+"};\n")


def worker(mode_root, target, receipt):
    root,path = map(canonical,(mode_root,target))
    inside = path.relative_to(root).parts
    require(root.name == WORKER_DIR and len(inside) in (1, 2)
            and inside[-1] == WORKER_NAME
            and (len(inside) == 1 or CONFIG.fullmatch(inside[0]))
            and os.access(path,os.X_OK), "not the build-owned isolated helper")
    sha,size = member(path,kind=2)
    save_header(receipt,cpp_text("scanner",str(path))+cpp_text("scannerSha256",sha)+
                f"inline constexpr std::uint64_t scannerBytes = UINT64_C({size});\n")


if __name__ == "__main__":
    try:
        if len(sys.argv) == 6 and sys.argv[1] == "bundle":
            bundle(*sys.argv[2:])
        elif len(sys.argv) == 5 and sys.argv[1] == "worker":
            worker(*sys.argv[2:])
        else:
            raise ValueError("expected fixed CMake target arguments")
    except (OSError, ValueError, TypeError, OverflowError, RecursionError, plistlib.InvalidFileException):
        raise SystemExit("stopped Apple Silicon build receipt refused") from None
