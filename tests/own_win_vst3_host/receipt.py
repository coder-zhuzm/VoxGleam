"""Hash this private Windows build's two exact PE targets as data, never run them."""
import hashlib
import os
from pathlib import Path
import re
import stat
import struct
import sys

TARGET_DIR = "VoxGleamWinStoppedFixture_artefacts"
BUNDLE = "VoxGleam.vst3"
IMAGE = Path("Contents/x86_64-win/VoxGleam.vst3")
WORKER_DIR = "factory-bin"
WORKER = "vg_win_own_vst3_factory.exe"
CONFIG = re.compile(r"[A-Za-z0-9][A-Za-z0-9_-]{0,31}\Z")
DRIVE = re.compile(r"[A-Za-z]:\Z")
LIMIT = 256 * 1024 * 1024


def require(value, reason):
    if not value:
        raise ValueError(reason)


def no_reparse(path):
    return not (path.lstat().st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT)


def canonical(arg):
    p = Path(arg)
    require(os.name == "nt" and p.is_absolute() and DRIVE.fullmatch(p.drive)
            and all(no_reparse(q) for q in (*p.parents, p)), "not a regular local build path")
    resolved = p.resolve(strict=True)
    require(p == resolved, "aliased build path")
    return resolved


def roster(directory, names):
    require(directory.is_dir() and {item.name for item in directory.iterdir()} == names,
            "unexpected VST3 package roster")


def stamp(info):
    return (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns)


def x64_pe_sha(image, dll):
    with image.open("rb") as stream:
        info = os.fstat(stream.fileno())
        require(stat.S_ISREG(info.st_mode) and info.st_nlink == 1 and 96 <= info.st_size <= LIMIT,
                "not a bounded singly-linked PE file")
        dos = stream.read(64)
        require(len(dos) == 64 and dos[:2] == b"MZ", "not a DOS/PE image")
        at = struct.unpack_from("<I", dos, 60)[0]
        require(64 <= at <= min(1024 * 1024, info.st_size - 26), "invalid PE offset")
        stream.seek(at)
        header = stream.read(26)
        require(len(header) == 26 and header[:4] == b"PE\0\0", "not a PE header")
        machine, sections, _, _, _, optional, flags, magic = struct.unpack_from("<HHIIIHHH", header, 4)
        require(machine == 0x8664 and 0 < sections <= 96 and magic == 0x20B
                and 112 <= optional <= 4096 and at + 24 + optional + 40 * sections <= info.st_size
                and flags & 0x0002 and bool(flags & 0x2000) == dll, "not the target PE32+ kind")
        stream.seek(0)
        sha = hashlib.sha256()
        remaining = info.st_size
        while remaining:
            chunk = stream.read(min(128 * 1024, remaining))
            require(chunk, "PE changed while generating receipt")
            sha.update(chunk)
            remaining -= len(chunk)
        require(not stream.read(1) and stamp(os.fstat(stream.fileno())) == stamp(info),
                "PE changed while generating receipt")
        return sha.hexdigest(), info.st_size


def cpp_path(name, path):
    # No compiler codepage dependency or escape ambiguity (UTF-16 Win32 paths).
    chars = [v[0] for v in struct.iter_unpack("<H", str(path).encode("utf-16-le"))]
    data = ",".join(f"static_cast<wchar_t>(0x{unit:04x})" for unit in chars)
    return f"inline constexpr wchar_t {name}[] = {{{data},0}};\n"


def cpp_stamp(name, image, dll):
    sha, count = x64_pe_sha(image, dll)
    return (f'inline constexpr char {name}Sha256[] = "{sha}";\n'
            f"inline constexpr std::uint64_t {name}Bytes = UINT64_C({count});\n")


def save(output, source):
    dest = Path(output)
    dest.parent.mkdir(parents=True, exist_ok=True)
    staging = dest.with_suffix(".hpp.stage")
    staging.write_text("#pragma once\n#include <cstdint>\nnamespace vgWinLabBuild {\n"+source+"}\n",
                       encoding="ascii")
    staging.replace(dest)


def bundle(root_arg, package_arg, dll_arg, output):
    root, package, image = map(canonical, (root_arg, package_arg, dll_arg))
    parts = package.relative_to(root).parts
    require(root.name == TARGET_DIR and len(parts) in (2, 3) and parts[-2:] == ("VST3", BUNDLE)
            and (len(parts) == 2 or CONFIG.fullmatch(parts[0])) and image == package / IMAGE,
            "not the private CMake target's expected package/PE")
    roster(package, {"Contents"})
    roster(package / "Contents", {"x86_64-win"})
    roster(image.parent, {BUNDLE})
    save(output, cpp_path("bundle", package) + cpp_stamp("binary", image, dll=True))


def worker(root_arg, worker_arg, output):
    root, image = map(canonical, (root_arg, worker_arg))
    parts = image.relative_to(root).parts
    require(root.name == WORKER_DIR and len(parts) in (1, 2) and parts[-1] == WORKER
            and (len(parts) == 1 or CONFIG.fullmatch(parts[0])),
            "not the private factory helper from this build")
    save(output, cpp_path("scanner", image) + cpp_stamp("scanner", image, dll=False))


if __name__ == "__main__":
    try:
        if len(sys.argv) == 6 and sys.argv[1] == "bundle":
            bundle(*sys.argv[2:])
        elif len(sys.argv) == 5 and sys.argv[1] == "worker":
            worker(*sys.argv[2:])
        else:
            raise ValueError("expected fixed CMake target arguments")
    except (OSError, ValueError, TypeError, OverflowError, struct.error) as error:
        # Errors here are fixed text, or OSError of the user's explicit build.
        raise SystemExit(f"stopped Windows build receipt refused: {error}") from None
