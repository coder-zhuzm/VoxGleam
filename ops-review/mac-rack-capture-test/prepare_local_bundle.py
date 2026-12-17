"""Private static assembly/check for Rack Capture Test; never launches, signs or records."""

import argparse
import json
from pathlib import Path
import plistlib
import re
import stat
import sys
from xml.parsers.expat import ExpatError

NAME = "VoxGleam Rack Capture Test"
APP = f"{NAME}.app"
BUNDLE_ID = "app.voxgleam.desktop.rack-capture-test"
INFO = "Contents/Info.plist"
EXEC = f"Contents/MacOS/{NAME}"
METER = "Contents/Frameworks/libebur128.1.dylib"
SEAL = "Contents/_CodeSignature/CodeResources"
REQUIRED = {INFO, EXEC}
OPTIONAL = {"Contents/PkgInfo", "Contents/Resources/Icon.icns",
            "Contents/Resources/RecentFilesMenuTemplate.nib"}
MIC = "NSMicrophoneUsageDescription"
MIC_PURPOSE = ("Test recording only, after choosing an input and explicitly clicking Record. "
               "The rack does not monitor or stream.")


def audit_bundle(policy, path, *, meter, sealed):
    pf = policy.pf
    pf.require(path.name == APP, "wrong_capture_bundle_name")
    required = REQUIRED | ({METER} if meter else set()) | ({SEAL} if sealed else set())
    found = pf.inventory(path, required | OPTIONAL)
    pf.require(required <= found.keys(), "incomplete_capture_bundle")
    pf.require(found[INFO].st_size <= pf.MB, "invalid_capture_plist")
    content, plist_sha = pf.snapshot(path / INFO, found[INFO])
    try:
        plist = plistlib.loads(content)
    except (ValueError, plistlib.InvalidFileException, ExpatError):
        raise pf.Rejected("invalid_capture_plist") from None
    pf.require(isinstance(plist, dict) and plist.get("CFBundleIdentifier") == BUNDLE_ID
               and plist.get("CFBundleExecutable") == NAME and plist.get("CFBundlePackageType") == "APPL",
               "wrong_capture_identity")
    use = plist.get(MIC)
    pf.require(use == MIC_PURPOSE, "wrong_rack_capture_mic_purpose")
    pf.require(not any(not isinstance(k, str) or (k.endswith("UsageDescription") and k != MIC) for k in plist)
               and "LSEnvironment" not in plist and not plist.get("LSBackgroundOnly", False)
               and not plist.get("LSUIElement", False), "unexpected_capture_plist_privilege")
    pf.require(bool(found[EXEC].st_mode & stat.S_IXUSR), "capture_binary_not_executable")
    _, executable_sha = policy.binary(path / EXEC, found[EXEC], "desktop")
    checksums = {INFO: plist_sha, EXEC: executable_sha}
    if meter:
        _, checksums[METER] = policy.binary(path / METER, found[METER], "meter")
    return found, checksums


def create_private_bundle(policy, built, meter, digest, dest):
    pf = policy.pf
    pf.require(dest.name == APP and not dest.exists() and not dest.is_symlink(),
               "capture_destination_exists_or_wrong_name")
    pf.require(built.resolve(strict=True) not in dest.parent.resolve(strict=True).parents
               and built.resolve(strict=True) != dest.parent.resolve(strict=True),
               "capture_destination_inside_build")
    found, hashes = audit_bundle(policy, built, meter=False, sealed=False)
    meter_stat = policy.input_file(meter)
    _, measured = policy.binary(meter, meter_stat, "meter")
    pf.require(re.fullmatch(r"[0-9a-f]{64}", digest) is not None and measured == digest,
               "capture_meter_digest_mismatch")
    dest.mkdir(mode=0o700)  # exclusive; all following writes are inside this new private bundle
    for name, source_stat in sorted(found.items()):
        policy.copy_regular(built / name, dest / name, source_stat,
                            0o755 if name == EXEC else 0o644, hashes.get(name))
    policy.copy_regular(meter, dest / METER, meter_stat, 0o644, digest)
    _, observed = audit_bundle(policy, dest, meter=True, sealed=False)
    pf.require(observed == {**hashes, METER: digest}, "capture_stage_digest_mismatch")
    return observed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    stage = modes.add_parser("stage")
    for name in ("src", "built", "meter"):
        stage.add_argument(name, type=Path)
    stage.add_argument("meter_sha256")
    stage.add_argument("app", type=Path)
    verify = modes.add_parser("verify")
    verify.add_argument("src", type=Path)
    verify.add_argument("app", type=Path)
    args = parser.parse_args()
    # The build driver checks this local source tree's literal immutable pin
    # and clean status before staging. Import only its established Mach-O and
    # regular-file rules, not the normal VoxGleam release bundle schema.
    sys.path.insert(0, str(args.src.resolve(strict=True) / "scripts" / "release"))
    import stage_macos as policy
    try:
        if args.mode == "stage":
            hashes = create_private_bundle(policy, args.built, args.meter, args.meter_sha256, args.app)
        else:
            _, hashes = audit_bundle(policy, args.app, meter=True, sealed=True)
        print(json.dumps({"profile": "local-rack-capture-test", "bundleId": BUNDLE_ID,
                          "microphonePurpose": "declared", "hashes": hashes,
                          "runtime": "not_started", "distribution": "blocked"}, sort_keys=True))
    except (policy.pf.Rejected, OSError, ValueError) as exc:
        print(json.dumps({"profile": "local-rack-capture-test", "error": str(exc)
                          if isinstance(exc, policy.pf.Rejected) else "invalid_or_unreadable",
                          "distribution": "blocked"}, sort_keys=True), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
