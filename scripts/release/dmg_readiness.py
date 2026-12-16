"""Report the reviewed layout of a future macOS disk image; never create or mount one."""
import argparse
import json
import os
from pathlib import Path
import stat
import sys

sys.dont_write_bytecode = True
import plan_update as release
import preflight as pf

TARGET = "macos27-arm64"


def report(stage, receipt_path, expected_sha256):
    pf.require(os.name == "posix", "dmg_requires_posix_mode_checks")
    root = stage.resolve(strict=True)
    anchor = receipt_path.resolve(strict=True)
    pf.require(anchor != root and root not in anchor.parents, "receipt_inside_stage")
    receipt, digest = release.load_object(receipt_path)
    pf.require(release.matches(expected_sha256, release.SHA256) and digest == expected_sha256,
               "receipt_digest_not_confirmed")
    details = release.receipt_info(receipt, TARGET, "desktop")
    release.verify_candidate(stage, receipt, TARGET, "desktop", details)
    # The mac stage check validates allowed paths, direct-link policy and both
    # Mach-O headers. Reconfirm inventory and execute mode without accepting
    # a legacy layout or a Windows profile.
    files = receipt["files"]
    source = pf.inventory(stage, set(files))
    pf.require(source.keys() == files.keys(), "dmg_inventory_mismatch")
    pf.require(files[pf.GUI].get("ownerExecutable") is True
               and bool(source[pf.GUI].st_mode & stat.S_IXUSR), "macos_not_executable")
    content = []
    for name in sorted(files):
        value = files[name]
        pf.require(source[name].st_size == value["size"], "dmg_inventory_changed")
        content.append({"path": name, "size": value["size"], "sha256": value["sha256"],
                        "role": "bundle_member" if name.startswith(pf.APP) else "document"})
    version = receipt["projectVersion"]
    return {
        "schema": 1, "kind": "voxgleam-local-dmg-readiness", "status": "static_layout_only",
        "target": TARGET, "component": "desktop", "version": version,
        "sourceCommitClaim": receipt["sourceCommitClaim"], "stageReceiptSHA256": digest,
        "staticStageReceiptRecomputed": True,
        "proposedImage": {
            "name": f"VoxGleam-{version}-{TARGET}-desktop.dmg", "volumeLabel": f"VoxGleam {version}",
            "app": "VoxGleam.app", "bundleIdentifier": "app.voxgleam.desktop", "architecture": "arm64",
            "additionalAliases": "not_included", "layout": content,
            "created": False, "mounted": False, "size": None, "sha256": None,
        },
        "releaseGates": {
            "nativeCleanMachineLaunch": "not_verified",
            "nativeBundledMeterResolution": "not_verified",
            "trustedPublisherSignature": "not_verified",
            "bundleNotarization": "not_verified",
            "exactDmgBuildAndInspection": "not_performed",
            "exactDmgSignatureAndNotarization": "not_verified",
            "explicitReleaseApproval": "not_granted",
        },
        "distribution": "blocked",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", required=True, type=Path)
    parser.add_argument("--receipt", required=True, type=Path)
    parser.add_argument("--expected-receipt-sha256", required=True)
    args = parser.parse_args()
    try:
        print(json.dumps(report(args.stage, args.receipt, args.expected_receipt_sha256), indent=2, sort_keys=True))
        return 0
    except (pf.Rejected, OSError, ValueError, RuntimeError) as exc:
        reason = str(exc) if isinstance(exc, pf.Rejected) else "unreadable_or_invalid"
        print(json.dumps({"error": reason, "distribution": "blocked"}), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
