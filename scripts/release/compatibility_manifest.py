"""Read-only compatibility report for exactly three reviewed release candidates."""
import argparse
import json
import os
from pathlib import Path
import stat
import struct
import sys
import zipfile

sys.dont_write_bytecode = True
import archive_candidate as archive
import dmg_readiness as dmg
import plan_update as release
import preflight as pf

PROFILES = {
    "win-desktop": ("windows-x64", "desktop"),
    "win-cli": ("windows-x64", "cli"),
    "mac-desktop": ("macos27-arm64", "desktop"),
}


def require_sha(actual, expected, code):
    pf.require(release.matches(expected, release.SHA256) and actual == expected, code)


def check_explicit_paths(stages, records, evidence):
    roots = [stage.resolve(strict=True) for stage in stages]
    for index, path in enumerate(roots):
        for other in roots[:index]:
            pf.require(path != other and path not in other.parents and other not in path.parents,
                       "overlapping_candidate_stages")
    seen = set()
    for path in (*records, *evidence):
        resolved = path.resolve(strict=True)
        pf.require(resolved not in seen, "duplicate_evidence_path")
        pf.require(all(resolved != root and root not in resolved.parents for root in roots),
                   "evidence_inside_candidate_stage")
        seen.add(resolved)


def parse_evidence(args):
    result = {name: [] for name in PROFILES}
    for profile, path, sha, report, report_sha in args:
        pf.require(profile in PROFILES, "unsupported_zip_profile")
        pf.require(len(result[profile]) < 2, "too_many_zip_evidence_records")
        pf.require(release.matches(sha, release.SHA256) and release.matches(report_sha, release.SHA256),
                   "invalid_zip_evidence_digest")
        result[profile].append((Path(path), sha, Path(report), report_sha))
    return result


def staged_plan(stage, receipt, expected, target, component):
    # Anchor before interpreting the receipt or reading any packaged bytes.
    _, digest = release.load_object(receipt)
    require_sha(digest, expected, "stage_receipt_digest_not_confirmed")
    plan = archive.plan(argparse.Namespace(stage=stage, receipt=receipt, target=target,
                                           component=component, write_zip_to=None))
    require_sha(plan["stageReceiptSHA256"], digest, "stage_receipt_changed")
    return plan


def zip_envelope(path, state, entries):
    # The shipped candidate writer uses seekable ZIP32, no data descriptors,
    # no extras and ASCII names. Pin the central-directory extent before we
    # give the bytes to ZipFile, which otherwise accepts large metadata.
    local_bytes = sum(30 + len(row["path"]) + row["size"] for row in entries)
    central_bytes = sum(46 + len(row["path"]) for row in entries)
    pf.require(state.st_size == local_bytes + central_bytes + 22, "zip32_expected_size_mismatch")
    with path.open("rb") as stream:
        stream.seek(-22, os.SEEK_END)
        footer = stream.read(22)
    pf.require(len(footer) == 22, "zip32_end_changed")
    expected = (b"PK\x05\x06", 0, 0, len(entries), len(entries), central_bytes, local_bytes, 0)
    pf.require(struct.unpack("<4s4H2IH", footer) == expected, "unsupported_zip32_envelope")


def verify_zip(plan, explicit):
    path, expected_archive, summary_path, expected_summary = explicit
    summary, report_sha = release.load_object(summary_path)
    require_sha(report_sha, expected_summary, "zip_receipt_digest_not_confirmed")
    pf.require(path.name == plan["archive"]["name"], "zip_candidate_filename_mismatch")
    state = pf.safe_stat(path)
    pf.require(stat.S_ISREG(state.st_mode) and state.st_nlink == 1, "invalid_zip_evidence_file")
    descriptor = dict(plan["archive"], mode="local_candidate_written", size=state.st_size,
                      sha256=expected_archive, entriesReopenedAndVerified=True)
    expected = dict(plan, archive=descriptor)
    pf.require(release.canonical(expected) == release.canonical(summary), "zip_receipt_mismatch")
    zip_envelope(path, state, plan["members"])
    _, actual_sha = pf.snapshot(path, state)
    require_sha(actual_sha, expected_archive, "zip_archive_digest_mismatch")
    archive.check_archive(path, plan["members"])
    pf.require(archive.state_key(pf.safe_stat(path)) == archive.state_key(state), "zip_archive_changed")
    return {"name": path.name, "archiveSHA256": actual_sha, "bytes": state.st_size,
            "archiveReceiptSHA256": report_sha, "manifestAndPortableMetadata": "verified"}


def zip_assessment(evidence):
    assessment = "not_checked"
    if len(evidence) == 1:
        assessment = "one_archive_verified"
    elif len(evidence) == 2:
        assessment = ("two_archive_digests_match" if evidence[0]["archiveSHA256"] == evidence[1]["archiveSHA256"]
                      else "two_verified_archives_differ")
    return {"status": assessment, "independentRebuildProvenance": "not_attested", "evidence": evidence}


def profile_report(profile, plan, evidence):
    target, component = PROFILES[profile]
    native = [
        "Run the exact archive candidate on clean Windows 10/11 x64 and record runtime dependencies, startup and export.",
        "Independently verify publisher signing and trust on the exact Windows assets.",
    ] if target == "windows-x64" else [
        "Run the exact bundle on clean macOS 27 arm64 without a workstation-supplied meter; record startup and export.",
        "Independently verify the exact signed bundle, notarization and final image rather than the static layout report.",
    ]
    results = zip_assessment(evidence)
    if results["status"] == "two_verified_archives_differ":
        native.insert(0, "Resolve why two verified ZIPs have different bytes before seeking release.")
    elif results["status"] != "two_archive_digests_match" and target == "windows-x64":
        native.insert(0, "Retain two separately built ZIPs and compare the exact archived bytes.")
    return {
        "profile": profile, "target": target, "component": component, "stageStaticChecks": "recomputed",
        "stageReceiptSHA256": plan["stageReceiptSHA256"],
        "fileManifest": plan["members"], "dependencies": plan["dependencies"],
        "zipReproducibility": results, "nativeSmoke": "not_verified", "publisherSigning": "not_verified",
        "notarization": "not_applicable_to_windows" if target == "windows-x64" else "not_verified",
        "manualBlockers": native,
    }


def manifest(args):
    pf.require(os.name == "posix", "manifest_requires_posix_bundle_mode_checks")
    evidence = parse_evidence(args.zip_evidence)
    specs = {profile: (Path(values[0]), Path(values[1]), values[2])
             for profile, values in (("win-desktop", args.win_desktop), ("win-cli", args.win_cli),
                                      ("mac-desktop", args.mac_desktop))}
    flat = [entry for records in evidence.values() for zip_path, _, receipt_path, _ in records
            for entry in (zip_path, receipt_path)]
    check_explicit_paths([spec[0] for spec in specs.values()], [spec[1] for spec in specs.values()], flat)
    plans = {profile: staged_plan(*spec, *PROFILES[profile]) for profile, spec in specs.items()}
    identities = {(plan["version"], plan["sourceCommitClaim"],
                   release.canonical(plan["dependencies"]["expectedPins"])) for plan in plans.values()}
    pf.require(len(identities) == 1, "release_identity_mismatch")
    meter_sha = [next(row["sha256"] for row in plans[profile]["members"] if row["path"] == "ebur128.dll")
                 for profile in ("win-desktop", "win-cli")]
    pf.require(meter_sha[0] == meter_sha[1], "windows_meter_binary_mismatch")
    mac_report = dmg.report(*specs["mac-desktop"])
    results = [profile_report(profile, plan, [verify_zip(plan, item) for item in evidence[profile]])
               for profile, plan in plans.items()]
    reference = plans["win-desktop"]
    return {
        "schema": 1, "kind": "voxgleam-release-compatibility-manifest",
        "version": reference["version"], "sourceCommitClaim": reference["sourceCommitClaim"],
        "sharedExpectedDependencyPins": reference["dependencies"]["expectedPins"],
        "sharedWindowsMeterSHA256": meter_sha[0], "profiles": results, "macDmgReadiness": mac_report,
        "vst3": "not_in_scope", "publicBeta": "not_authorized",
        "releaseGates": {"publisherTrust": "not_verified", "nativeCompatibility": "not_verified",
                         "releaseApproval": "not_granted"},
        "manualBlockers": [
            "Verify real startup, meter/runtime behavior and export on the stated hardware and operating systems.",
            "Review licenses, approved publisher trust and platform policy before any release.",
            "Record independently verified archive/build provenance and obtain explicit manual release approval.",
        ],
        "distribution": "blocked",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for profile in PROFILES:
        parser.add_argument("--" + profile, nargs=3, required=True, metavar=("STAGE", "RECEIPT", "RECEIPT_SHA256"))
    parser.add_argument("--zip-evidence", nargs=5, action="append", default=[],
                        metavar=("PROFILE", "ZIP", "ZIP_SHA256", "ZIP_RECEIPT", "ZIP_RECEIPT_SHA256"))
    args = parser.parse_args()
    try:
        print(json.dumps(manifest(args), indent=2, sort_keys=True))
        return 0
    except (pf.Rejected, OSError, ValueError, RuntimeError, zipfile.BadZipFile) as error:
        reason = str(error) if isinstance(error, pf.Rejected) else "unreadable_or_invalid"
        print(json.dumps({"error": reason, "distribution": "blocked"}, sort_keys=True), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
