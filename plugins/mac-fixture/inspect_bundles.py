#!/usr/bin/env python3
"""Read only the two first-party build-tree bundles; never import/load plug-ins."""

import argparse
import contextlib
import json
import os
import plistlib
import re
import stat
import struct
from pathlib import Path
from xml.parsers.expat import ExpatError


PRODUCT = "VoxGleam Mac Fixture"
BUNDLE_ID = "local.voxgleam.macfixture"
ARTEFACT_DIR = "VoxGleamMacFixture_artefacts"
AU_ID = {"type": "aufx", "subtype": "VgMf", "manufacturer": "VgLm",
         "factoryFunction": "VoxGleamMacFixtureAUFactory"}
PLIST_LIMIT = 128 * 1024
CONFIG = re.compile(r"[A-Za-z0-9][A-Za-z0-9_-]{0,31}\Z")
VERSION = re.compile(r"[0-9]+(?:\.[0-9]+){0,3}\Z")
MACH_HEADER = struct.Struct("<IiiIIIII")
MH_MAGIC_64 = 0xFEEDFACF
CPU_TYPE_ARM64 = 0x0100000C
MH_BUNDLE = 0x8


class Rejected(ValueError):
    """A fixed diagnostic; safe to report without exposing a local path."""


def require(check, reason):
    if not check:
        raise Rejected(reason)


def location(root, supplied, kind, suffix):
    # The IDE's CMake target artifacts are the sole intended inputs.
    # Support both no-config and per-configuration output layouts.
    parts = Path(supplied).absolute().relative_to(root).parts
    require(len(parts) in (2, 3), "unexpected fixture path depth")
    require(parts[-2:] == (kind, PRODUCT + suffix), "not an accepted fixture filename/directory")
    require(len(parts) == 2 or CONFIG.fullmatch(parts[0]), "invalid configuration directory")
    return parts


@contextlib.contextmanager
def open_parts(root_fd, parts):
    # Descriptor-relative traversal avoids following symlinks swapped in
    # between a pathname preflight and open. No recursive directory walks.
    current = os.dup(root_fd)
    try:
        for name in parts[:-1]:
            next_fd = os.open(name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=current)
            os.close(current)
            current = next_fd
        mode = os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK
        leaf = os.open(parts[-1], mode, dir_fd=current)
        try:
            info = os.fstat(leaf)
            require(stat.S_ISREG(info.st_mode), "fixture member is not a regular file")
            with os.fdopen(leaf, "rb", closefd=False) as stream:
                yield stream, info
        finally:
            os.close(leaf)
    finally:
        os.close(current)


def read_plist(root_fd, bundle):
    with open_parts(root_fd, bundle + ("Contents", "Info.plist")) as (stream, info):
        require(0 < info.st_size <= PLIST_LIMIT, "unexpected Info.plist size")
        data = stream.read(PLIST_LIMIT + 1)
        require(0 < len(data) <= PLIST_LIMIT, "Info.plist changed or too large")
    value = plistlib.loads(data)
    require(isinstance(value, dict), "Info.plist is not a dictionary")
    require(value.get("CFBundleIdentifier") == BUNDLE_ID, "bundle identifier does not match fixture")
    require(value.get("CFBundleExecutable") == PRODUCT, "unexpected executable name")
    version = value.get("CFBundleShortVersionString")
    require(isinstance(version, str) and len(version) <= 32 and VERSION.fullmatch(version),
            "invalid fixture version")
    return value, version


def check_thin_arm64(root_fd, bundle):
    path = bundle + ("Contents", "MacOS", PRODUCT)
    with open_parts(root_fd, path) as (stream, info):
        raw = stream.read(MACH_HEADER.size)
        require(len(raw) == MACH_HEADER.size, "truncated Mach-O header")
        magic, cpu, subtype, kind, commands, command_size, _, _ = MACH_HEADER.unpack(raw)
        require(magic == MH_MAGIC_64 and cpu == CPU_TYPE_ARM64 and subtype in (0, 1)
                and kind == MH_BUNDLE, "not an ordinary thin arm64 Mach-O bundle")
        require(0 < commands <= command_size // 8 and
                command_size <= info.st_size - MACH_HEADER.size,
                "invalid Mach-O load command extent")


def inspect(root_fd, bundle, kind):
    metadata, version = read_plist(root_fd, bundle)
    check_thin_arm64(root_fd, bundle)
    result = {"format": kind, "bundle": bundle[-1], "bundle_id": BUNDLE_ID,
              "version": version, "architecture": "arm64-thin"}
    if kind == "AUv2":
        entries = metadata.get("AudioComponents")
        require(isinstance(entries, list) and len(entries) == 1 and isinstance(entries[0], dict),
                "expected exactly one AUv2 AudioComponents entry")
        require(all(entries[0].get(key) == value for key, value in AU_ID.items()),
                "AUv2 effect identifier/factory name differs from fixture")
        result["audio_component"] = AU_ID
    return result


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--artefacts", required=True, type=Path)
    cli.add_argument("--vst3", required=True, type=Path)
    cli.add_argument("--au", required=True, type=Path)
    args = cli.parse_args()
    try:
        require(os.name == "posix" and hasattr(os, "O_NOFOLLOW"), "requires POSIX no-follow open")
        root = args.artefacts.absolute()
        require(root.name == ARTEFACT_DIR, "expected the fixture build artefact directory")
        vst = location(root, args.vst3, "VST3", ".vst3")
        au = location(root, args.au, "AU", ".component")
        require(vst[:-2] == au[:-2], "fixture bundles must be from the same configuration path")
        root_fd = os.open(root, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
        try:
            records = [inspect(root_fd, vst, "VST3"), inspect(root_fd, au, "AUv2")]
        finally:
            os.close(root_fd)
        require(records[0]["version"] == records[1]["version"], "fixture versions don't match")
    except Rejected as err:
        cli.exit(2, "Mac fixture metadata rejected: " + str(err) + "\n")
    except (OSError, ValueError, TypeError, OverflowError, RecursionError, ExpatError):
        # No external paths, raw plist contents, or traceback in output.
        cli.exit(2, "Mac fixture metadata rejected: malformed or missing fixture files\n")
    print(json.dumps({"schema": 1, "evidence": "build-tree-metadata-only",
                      "load_attempted": False, "host_compatible": None, "bundles": records},
                     ensure_ascii=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
