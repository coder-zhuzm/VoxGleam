"""Plan a local deterministic ZIP, or explicitly write a non-distributable candidate."""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import stat
import sys
import tempfile
import zipfile

sys.dont_write_bytecode = True
import plan_update as release
import preflight as pf
import windows_pe_policy as pep

DOS_TIME = (1980, 1, 1, 0, 0, 0)
MAX_TOTAL_BYTES = 2 * 1024**3 - 1024**2  # ZIP32 with room for headers/directories.


def outside(path, stage):
    destination = path.resolve(strict=True)
    pf.require(destination != stage and stage not in destination.parents, "path_inside_stage")
    return destination


def state_key(value):
    return value.st_dev, value.st_ino, value.st_size, value.st_mtime_ns, value.st_mode


def members(stage, receipt):
    found = pf.inventory(stage, set(receipt["files"]))
    pf.require(found.keys() == receipt["files"].keys(), "archive_inventory_mismatch")
    names, manifest, total = set(), [], 0
    for name, s in sorted(found.items()):
        path = PurePosixPath(name)
        pf.require(name.isascii() and name == path.as_posix() and not path.is_absolute()
                   and all(part not in ("", ".", "..") for part in path.parts)
                   and not any(c in name for c in ("\\", ":"))
                   and all(" " <= c < "\x7f" for c in name)
                   and name.casefold() not in names, "unsafe_archive_member")
        names.add(name.casefold())
        metadata = receipt["files"][name]
        pf.require(s.st_size == metadata["size"], "archive_member_size_changed")
        mode = 0o755 if name == pf.GUI else 0o644
        if name == pf.GUI:
            pf.require(os.name == "posix" and bool(s.st_mode & stat.S_IXUSR)
                       and metadata.get("ownerExecutable") is True, "mac_executable_not_verified")
        manifest.append({"path": name, "size": s.st_size, "sha256": metadata["sha256"],
                         "mode": f"{mode:04o}"})
        total += s.st_size
    pf.require(total <= MAX_TOTAL_BYTES, "archive_zip32_budget")
    return manifest, found


def write_member(zipped, stage, entry, original):
    source = stage / entry["path"]
    pf.require(state_key(pf.safe_stat(source)) == state_key(original), "archive_member_changed")
    info = zipfile.ZipInfo(entry["path"], DOS_TIME)
    info.create_system = 3  # Unix permissions are encoded even on Windows.
    info.external_attr = (stat.S_IFREG | int(entry["mode"], 8)) << 16
    info.compress_type = zipfile.ZIP_STORED
    info.file_size = entry["size"]
    sha, count = hashlib.sha256(), 0
    with source.open("rb") as src, zipped.open(info, "w") as dst:
        while block := src.read(pf.MB):
            count += len(block)
            pf.require(count <= entry["size"], "archive_member_changed")
            sha.update(block)
            dst.write(block)
    pf.require(count == entry["size"] and sha.hexdigest() == entry["sha256"]
               and state_key(pf.safe_stat(source)) == state_key(original), "archive_member_changed")


def check_archive(path, entries):
    with zipfile.ZipFile(path, "r") as zipped:
        infos = zipped.infolist()
        pf.require(not zipped.comment and len(infos) == len(entries), "archive_inventory_mismatch")
        for info, entry in zip(infos, entries):
            mode = stat.S_IFREG | int(entry["mode"], 8)
            pf.require(info.filename == entry["path"] and info.file_size == entry["size"]
                       and info.compress_size == entry["size"] and info.compress_type == zipfile.ZIP_STORED
                       and info.date_time == DOS_TIME and info.create_system == 3
                       and info.external_attr >> 16 == mode and not info.extra and not info.comment,
                       "archive_member_metadata_mismatch")
            digest = hashlib.sha256()
            with zipped.open(info, "r") as stream:
                while block := stream.read(pf.MB):
                    digest.update(block)
            pf.require(digest.hexdigest() == entry["sha256"], "archive_member_digest_mismatch")


def create_archive(stage, stage_root, out, name, entries, original):
    pf.require(stat.S_ISDIR(pf.safe_stat(out).st_mode), "archive_output_not_directory")
    output = outside(out, stage_root)
    destination = output / name
    pf.require(not os.path.lexists(destination), "archive_destination_exists")
    # Write privately within the output filesystem. The finished file is
    # linked under the final name only after full verification. No overwrite
    # fallback on a filesystem that cannot provide this operation.
    with tempfile.TemporaryDirectory(prefix=".vg-archive-", dir=output) as scratch:
        draft = Path(scratch) / "candidate.zip"
        with draft.open("xb") as stream:
            with zipfile.ZipFile(stream, "w", compression=zipfile.ZIP_STORED, allowZip64=False) as archive:
                for entry in entries:
                    write_member(archive, stage, entry, original[entry["path"]])
            stream.flush()
            os.fsync(stream.fileno())
        after = pf.inventory(stage, set(original))
        pf.require(after.keys() == original.keys()
                   and all(state_key(after[path]) == state_key(s) for path, s in original.items()),
                   "archive_stage_changed")
        check_archive(draft, entries)
        size = pf.safe_stat(draft)
        _, sha = pf.snapshot(draft, size)
        try:
            os.link(draft, destination)
        except FileExistsError:
            raise pf.Rejected("archive_destination_exists") from None
        except OSError:
            raise pf.Rejected("archive_exclusive_create_unavailable") from None
    return {"size": size.st_size, "sha256": sha, "entriesReopenedAndVerified": True}


def plan(args):
    stage_root = args.stage.resolve(strict=True)
    outside(args.receipt, stage_root)
    receipt, receipt_digest = release.load_object(args.receipt)
    details = release.receipt_info(receipt, args.target, args.component)
    if args.target == "windows-x64":
        pep.require_portable(details[3])
    release.verify_candidate(args.stage, receipt, args.target, args.component, details)
    entries, states = members(args.stage, receipt)
    name = f'VoxGleam-{receipt["projectVersion"]}-{args.target}-{args.component}.zip'
    archive = {"name": name, "mode": "dry_run", "compression": "stored", "format": "ZIP32",
               "entryTimestamp": "1980-01-01T00:00:00", "size": None, "sha256": None,
               "entriesReopenedAndVerified": False}
    if args.write_zip_to is not None:
        archive.update(create_archive(args.stage, stage_root, args.write_zip_to, name, entries, states))
        archive["mode"] = "local_candidate_written"
    return {
        "schema": 1, "kind": "voxgleam-local-archive-candidate", "target": args.target,
        "component": args.component, "version": receipt["projectVersion"],
        "sourceCommitClaim": receipt["sourceCommitClaim"], "stageReceiptSHA256": receipt_digest,
        "staticStageReceiptRecomputed": True, "members": entries, "archive": archive,
        "dependencies": {"expectedPins": details[2], "externalVCRuntimePrerequisiteDLLs": details[3]},
        "vst3": "not_included",
        "publisherTrust": "not_verified", "notarization": "not_verified",
        "nativeSmoke": "not_verified", "publicBeta": "not_authorized", "distribution": "blocked",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__,
        epilog="Standard Windows ZIPs require both the program and meter to have no external "
               "VC++ runtime imports. On rejection, rebuild both in fresh MSVC Release trees "
               "with CMP0091 NEW and CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded, then restage.")
    parser.add_argument("--target", required=True, choices=release.TARGETS)
    parser.add_argument("--component", required=True, choices=("desktop", "cli"))
    parser.add_argument("--stage", required=True, type=Path)
    parser.add_argument("--receipt", required=True, type=Path)
    parser.add_argument("--write-zip-to", type=Path, help="Explicit existing local output directory (otherwise dry-run)")
    args = parser.parse_args()
    try:
        print(json.dumps(plan(args), indent=2, sort_keys=True))
        return 0
    except (pf.Rejected, OSError, ValueError, RuntimeError, zipfile.BadZipFile, zipfile.LargeZipFile) as exc:
        error = str(exc) if isinstance(exc, pf.Rejected) else "unreadable_or_invalid"
        print(json.dumps({"error": error, "distribution": "blocked"}), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
