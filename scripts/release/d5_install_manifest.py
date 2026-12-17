"""Developer-only D5 manifest writer; no package, update, scan, or executable run."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import sys

sys.dont_write_bytecode = True
from preflight import Rejected, require, safe_stat

if os.name == "nt":
    import d5_windows_file_view as windows_files

MIB = 1024 * 1024
ROLES = ("binary", "plist", "pkg-info", "code-resources")
LAYOUTS = {
    "windows-x64": (
        "plugins/VoxGleam.vst3", "tools/voxgleam-vst3-scan-worker.exe",
        {"binary": "Contents/x86_64-win/VoxGleam.vst3"},
        {"binary"}, {"Contents", "Contents/x86_64-win"},
    ),
    "macos27-arm64": (
        "VoxGleam.app/Contents/PlugIns/VoxGleam.vst3",
        "VoxGleam.app/Contents/Helpers/voxgleam-vst3-scan-worker",
        {"binary": "Contents/MacOS/VoxGleam", "plist": "Contents/Info.plist",
         "pkg-info": "Contents/PkgInfo", "code-resources": "Contents/_CodeSignature/CodeResources"},
        {"binary", "plist"},
        {"Contents", "Contents/MacOS", "Contents/Resources", "Contents/_CodeSignature"},
    ),
}
VERSION = r"(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})"


def hex_id(value, length):
    return (type(value) is str and re.fullmatch(rf"[0-9a-f]{{{length}}}", value)
            and value != "0" * length)


def identity(target, version, source, build):
    require(target in LAYOUTS and re.fullmatch(VERSION, version)
            and all(int(part) <= 65535 for part in version.split(".")), "invalid_target_or_version")
    require(hex_id(source, 40) and hex_id(build, 64), "invalid_source_or_build")
    return {"target": target, "version": version, "source": source, "build": build}


def plain_stat(path):
    if os.name == "nt":
        return windows_files.observe(path)
    info = safe_stat(path)
    require(not (getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_OFFLINE),
            "offline_member")
    return info


def exact(path):
    require(path.is_absolute() and ".." not in path.parts, "explicit_absolute_path_required")
    if os.name == "nt":
        require(re.fullmatch(r"[A-Za-z]:", path.drive) and
                all(":" not in component for component in path.parts[1:]) and
                windows_files.fixed_drive(path.anchor), "local_fixed_drive_required")
    else:
        require(not os.fspath(path).startswith("//"), "explicit_absolute_path_required")
    for part in (*reversed(path.parents), path):
        plain_stat(part)
    require(path.resolve(strict=True) == path, "unresolved_alias")
    return path


def stamp(s):
    if os.name == "nt":
        return s  # Windows snapshots all come from the same native-handle API.
    return (s.st_dev, s.st_ino, s.st_mode, s.st_nlink, s.st_size, s.st_mtime_ns, s.st_ctime_ns)


def measure(path, limit, expected_size=None, capture=False):
    exact(path)
    before = plain_stat(path)
    require(stat.S_ISREG(before.st_mode) and before.st_nlink == 1 and 0 < before.st_size <= limit,
            "not_a_bounded_private_file")
    require(expected_size is None or before.st_size == expected_size, "reviewed_size_mismatch")
    if os.name == "nt":
        return windows_files.measure(path, before, capture)
    flags = os.O_RDONLY
    for option in ("O_BINARY", "O_NOFOLLOW", "O_NONBLOCK", "O_CLOEXEC"):
        flags |= getattr(os, option, 0)
    fd = os.open(path, flags)
    try:
        state = stamp(before)
        require(stamp(os.fstat(fd)) == state, "file_changed_while_opening")
        sha, data, remaining = hashlib.sha256(), bytearray(), before.st_size
        with os.fdopen(fd, "rb", closefd=False) as f:
            while remaining:
                chunk = f.read(min(128 * 1024, remaining))
                require(bool(chunk), "file_truncated")
                remaining -= len(chunk)
                sha.update(chunk)
                if capture:
                    data.extend(chunk)
            require(not f.read(1) and stamp(os.fstat(fd)) == state
                    and stamp(plain_stat(path)) == state, "file_changed_while_reading")
        return sha.hexdigest(), state, bytes(data)
    finally:
        os.close(fd)


def unique(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, "duplicate_review_field")
        result[key] = value
    return result


def refused_number(_):
    raise Rejected("invalid_review_number")


def reviewed_data(review_path, review_sha, declared, spec, root):
    exact(review_path)
    require(review_path != root and root not in review_path.parents, "review_must_be_outside_build")
    require(hex_id(review_sha, 64), "missing_independent_review_digest")
    actual, _, data = measure(review_path, 8192, capture=True)
    require(actual == review_sha, "review_digest_mismatch")
    reviewed = json.loads(data.decode("utf-8"), object_pairs_hook=unique, parse_constant=refused_number)
    require(type(reviewed) is dict and reviewed.keys() == {*declared, "schema", "kind", "parts", "worker"}
            and type(reviewed["schema"]) is int and reviewed["schema"] == 1
            and reviewed["kind"] == "voxgleam-reviewed-d5-build", "unsupported_review_record")
    require(all(reviewed[key] == value for key, value in declared.items()), "review_identity_mismatch")
    parts = reviewed["parts"]
    require(type(parts) is dict and spec[3] <= parts.keys() <= spec[2].keys(), "invalid_reviewed_bundle_roster")

    def artifact(row, limit):
        require(type(row) is dict and row.keys() == {"build", "size", "sha256"}, "invalid_reviewed_member")
        require(row["build"] == declared["build"], "mixed_reviewed_build")
        require(type(row["size"]) is int and 0 < row["size"] <= limit
                and hex_id(row["sha256"], 64), "invalid_reviewed_member")

    for role, part in parts.items():
        artifact(part, 256 * MIB if role == "binary" else MIB)
    artifact(reviewed["worker"], 16 * MIB)
    require(reviewed["worker"]["sha256"] != parts["binary"]["sha256"], "worker_and_bundle_same_content")
    return parts, reviewed["worker"]


def inventory(bundle, allowed_dirs, expected_paths, volume):
    exact(bundle)
    found, pending = {}, [bundle]
    while pending:
        directory = pending.pop()
        mode = plain_stat(directory)
        require(stat.S_ISDIR(mode.st_mode) and mode.st_dev == volume, "invalid_bundle_directory")
        found[directory.relative_to(bundle).as_posix()] = stamp(mode)
        with os.scandir(directory) as listing:
            for entry in listing:
                path = Path(entry.path)
                key = path.relative_to(bundle).as_posix()
                require(key in allowed_dirs or key in expected_paths, "unexpected_bundle_entry")
                info = plain_stat(path)
                require(info.st_dev == volume, "bundle_member_not_on_build_volume")
                if stat.S_ISDIR(info.st_mode):
                    require(key in allowed_dirs, "unexpected_bundle_directory")
                    pending.append(path)
                else:
                    require(key in expected_paths and stat.S_ISREG(info.st_mode)
                            and info.st_nlink == 1, "unexpected_bundle_member")
                    found[key] = stamp(info)
    require(expected_paths <= found.keys(), "missing_reviewed_bundle_member")
    return found


def generate(root, review, review_sha, target, version, source, build):
    declared = identity(target, version, source, build)
    spec = LAYOUTS[target]
    root = exact(root)
    start = plain_stat(root)
    require(root != Path(root.anchor) and stat.S_ISDIR(start.st_mode), "controlled_build_directory_required")
    parts, worker = reviewed_data(review, review_sha, declared, spec, root)
    bundle, worker_path, paths, _, dirs = spec
    chosen = root / bundle
    expected_paths = {paths[role] for role in parts}
    before = inventory(chosen, dirs, expected_paths, start.st_dev)

    lines = ["VGINSTALL1", *(f"{key} {value}" for key, value in declared.items()), f"bundle {bundle}"]
    for role in ROLES:
        if role not in parts:
            continue
        row = parts[role]
        sha, measured, _ = measure(chosen / paths[role], 256 * MIB if role == "binary" else MIB, row["size"])
        require(measured == before[paths[role]] and sha == row["sha256"], "reviewed_member_mismatch")
        lines.append(f"part {role} {build} {row['size']} {sha}")
    tool = root / worker_path
    sha, worker_state, _ = measure(tool, 16 * MIB, worker["size"])
    require(sha == worker["sha256"] and worker_state[0] == start.st_dev, "reviewed_worker_mismatch")
    require(inventory(chosen, dirs, expected_paths, start.st_dev) == before
            and stamp(plain_stat(tool)) == worker_state and stamp(plain_stat(root)) == stamp(start),
            "build_tree_changed_during_review")
    lines.append(f"worker {worker_path} {build} {worker['size']} {sha}")
    payload = ("\n".join(lines) + "\n").encode("ascii")
    require(len(payload) <= 4096, "manifest_size")
    return payload


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-root", required=True, type=Path)
    parser.add_argument("--review", required=True, type=Path)
    parser.add_argument("--review-sha256", required=True)
    parser.add_argument("--target", required=True, choices=tuple(LAYOUTS))
    parser.add_argument("--version", required=True)
    parser.add_argument("--source", required=True)
    parser.add_argument("--build", required=True)
    args = parser.parse_args()
    try:
        payload = generate(args.build_root, args.review, args.review_sha256, args.target,
                           args.version, args.source, args.build)
    except (Rejected, OSError, ValueError, UnicodeError, RuntimeError, OverflowError) as failure:
        print(f"refused: {failure if isinstance(failure, Rejected) else 'unreadable_or_invalid_input'}",
              file=sys.stderr)
        return 1
    # Binary stdout preserves canonical LF on Windows. No bytes are emitted
    # until the complete reviewed tree has passed.
    try:
        sys.stdout.buffer.write(payload)
        sys.stdout.buffer.flush()
    except OSError:
        return 1
    print(f"manifestSha256={hashlib.sha256(payload).hexdigest()}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
