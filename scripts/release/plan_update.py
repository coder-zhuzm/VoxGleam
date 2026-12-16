"""Read-only local release transition and rollback inventory; never applies an update."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import sys

sys.dont_write_bytecode = True
import preflight as pf
import stage_macos as mac
import stage_windows as win

TARGETS = ("windows-x64", "macos27-arm64")
MAX_IDLE_AGE_SECONDS = 120
SHA256 = r"[0-9a-f]{64}"
COMMIT = r"[0-9a-f]{40}"
PART = r"(0|[1-9][0-9]{0,5})"
VERSION = r"\.".join([PART] * 3)


def matches(value, pattern):
    return isinstance(value, str) and re.fullmatch(pattern, value) is not None


def canonical(value):
    return json.dumps(value, sort_keys=True, ensure_ascii=True, separators=(",", ":"))


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        pf.require(key not in result, "duplicate_json_key")
        result[key] = value
    return result


def reject_constant(_):
    raise pf.Rejected("invalid_json_number")


def load_object(path):
    s = pf.safe_stat(path)
    pf.require(stat.S_ISREG(s.st_mode) and s.st_nlink == 1 and 0 < s.st_size <= pf.MB,
               "invalid_input_record")
    data, digest = pf.snapshot(path, s)
    value = json.loads(data.decode("utf-8-sig"), object_pairs_hook=unique_object,
                       parse_constant=reject_constant)
    pf.require(isinstance(value, dict), "invalid_input_record")
    return value, digest


def activity(path, now):
    state, digest = load_object(path)
    pf.require(set(state) == {"schema", "kind", "observedAtUTC", "recording", "streaming"}
               and type(state["schema"]) is int and state["schema"] == 1
               and state["kind"] == "local_operator_observation", "invalid_activity_observation")
    observed = state["observedAtUTC"]
    pf.require(matches(observed, r"[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z"),
               "invalid_activity_time")
    timestamp = datetime.strptime(observed, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=timezone.utc)
    age = (now - timestamp).total_seconds()
    pf.require(0 <= age <= MAX_IDLE_AGE_SECONDS, "stale_or_future_activity_observation")
    pf.require(state["recording"] == "idle" and state["streaming"] == "idle", "capture_not_known_idle")
    return {"observedAtUTC": observed, "recording": "operator_claimed_idle",
            "streaming": "operator_claimed_idle", "sha256": digest, "notAnExecutionLease": True}


def receipt_info(receipt, target, component):
    pf.require(type(receipt.get("schema")) is int and receipt["schema"] == 1
               and receipt.get("distribution") == "blocked"
               and receipt.get("target") == target and receipt.get("vst3") == "not_included",
               "unsupported_receipt_or_target")
    version, commit = receipt.get("projectVersion"), receipt.get("sourceCommitClaim")
    pf.require(matches(version, VERSION) and matches(commit, COMMIT), "invalid_release_identity")
    pins = receipt.get("expectedDependencyCommits")
    pf.require(isinstance(pins, dict) and set(pins) == {"Juce", "Ebur128"}
               and all(matches(pin, COMMIT) for pin in pins.values()), "invalid_dependency_pins")
    files = receipt.get("files")
    pf.require(isinstance(files, dict), "invalid_file_inventory")
    if target == "windows-x64":
        program = win.EXES[component]
        meter = win.METER
        required = allowed = pf.DOCS | {program, meter}
        sibling = "cli" if component == "desktop" else "desktop"
        pf.require(receipt.get("manifestKind") == "voxgleam-windows-local-stage"
                   and receipt.get("package") == component
                   and receipt.get(component) == "static_checked"
                   and receipt.get(sibling) == "not_included", "windows_component_mismatch")
        policy = receipt.get("dependencyPolicy")
        pf.require(isinstance(policy, dict) and policy.get("staticImportsAndDelayImports") == "checked",
                   "windows_dependency_policy_missing")
        prerequisites = policy.get("externalVCRuntimePrerequisiteDLLs")
        pf.require(isinstance(prerequisites, list)
                   and all(isinstance(dll, str) and dll.endswith(".dll") and dll[:-4] in win.pep.VC
                           for dll in prerequisites)
                   and len(set(prerequisites)) == len(prerequisites), "invalid_runtime_prerequisites")
        meter_pin = receipt.get("meterSourceCommitClaim")
    else:
        program, meter = pf.GUI, pf.METER
        required = pf.DOCS | {program, meter, pf.INFO}
        allowed = required | mac.OPTIONAL
        policy = receipt.get("macBundlePolicy")
        pf.require(component == "desktop" and receipt.get("desktop") == "header_checked"
                   and receipt.get("cli") == "not_included" and receipt.get("staticChecks") == "passed"
                   and isinstance(policy, dict) and policy.get("meterLoadPath") == mac.INSTALL_NAME
                   and policy.get("meterDigestMatchesExpected") is True
                   and policy.get("dependencyPaths") == "checked", "mac_bundle_policy_missing")
        prerequisites = []
        meter_pin = policy.get("meterSourceCommitClaim")
    pf.require(meter_pin == pins["Ebur128"], "meter_pin_receipt_mismatch")
    pf.require(required <= files.keys() <= allowed, "invalid_file_inventory")
    for record in files.values():
        pf.require(isinstance(record, dict) and type(record.get("size")) is int
                   and 0 < record["size"] <= 512 * pf.MB and matches(record.get("sha256"), SHA256),
                   "invalid_file_inventory")
    return program, meter, pins, prerequisites


def nonoverlap(current, candidate, outside):
    # Resolve for containment comparisons only; original roots are still
    # passed to the release tooling that rejects linked stage entries.
    old = current.resolve(strict=True)
    new = candidate.resolve(strict=True)
    pf.require(old != new and old not in new.parents and new not in old.parents, "overlapping_release_trees")
    for path in outside:
        full = path.resolve(strict=True)
        pf.require(old not in full.parents and new not in full.parents, "record_inside_release_tree")


def rollback_inventory(stage, receipt):
    files = receipt["files"]
    found = pf.inventory(stage, set(files))
    pf.require(found.keys() == files.keys(), "rollback_inventory_mismatch")
    entries = {}
    for name, s in sorted(found.items()):
        expected = files[name]
        pf.require(s.st_size == expected["size"], "rollback_size_mismatch")
        data, sha = pf.snapshot(stage / name, s)
        pf.require(sha == expected["sha256"], "rollback_digest_mismatch")
        entry = entries[name] = {"size": s.st_size, "sha256": sha}
        if name == "VERSION.txt":
            pf.require(s.st_size <= pf.MB and data.decode("utf-8-sig").strip() == receipt["projectVersion"],
                       "rollback_version_mismatch")
        if name == pf.GUI:
            pf.require(os.name == "posix" and bool(s.st_mode & stat.S_IXUSR)
                       and expected.get("ownerExecutable") is True, "rollback_macos_executable_mode")
            entry["ownerExecutable"] = True
    return entries


def verify_candidate(stage, receipt, target, component, info):
    program, meter, pins, prerequisites = info
    commit, meter_pin = receipt["sourceCommitClaim"], pins["Ebur128"]
    meter_sha = receipt["files"][meter]["sha256"]
    if target == "windows-x64":
        program_sha = receipt["files"][program]["sha256"]
        checked, _ = win.scan(win.stage_paths(stage, component), component, commit, meter_pin,
                              program_sha, meter_sha, bool(prerequisites))
    else:
        mac.expected_meter(meter_pin, meter_sha)
        checked = mac.read_bundle(stage, commit, meter_pin, meter_sha)
    pf.require(canonical(checked) == canonical(receipt), "candidate_receipt_mismatch")


def plan(args):
    nonoverlap(args.current_tree, args.candidate_tree,
               (args.current_receipt, args.candidate_receipt, args.activity))
    # Fail early on unsafe capture state and check it again after reading assets.
    observed = activity(args.activity, datetime.now(timezone.utc))
    current, current_sha = load_object(args.current_receipt)
    candidate, candidate_sha = load_object(args.candidate_receipt)
    _, _, old_pins, old_requirements = receipt_info(current, args.target, args.component)
    next_info = receipt_info(candidate, args.target, args.component)
    _, _, new_pins, new_requirements = next_info
    old_version, new_version = (entry["projectVersion"] for entry in (current, candidate))
    new_parts = tuple(map(int, new_version.split(".")))
    old_parts = tuple(map(int, old_version.split(".")))
    pf.require(new_parts > old_parts, "candidate_not_newer")
    pf.require(old_pins == new_pins, "dependency_pin_change_requires_review")
    pf.require(set(new_requirements) <= set(old_requirements), "new_vc_runtime_prerequisite")
    originals = rollback_inventory(args.current_tree, current)
    verify_candidate(args.candidate_tree, candidate, args.target, args.component, next_info)
    pf.require(observed == activity(args.activity, datetime.now(timezone.utc)), "activity_observation_changed")
    return {
        "schema": 1, "kind": "voxgleam-local-update-plan", "status": "plan_only",
        "target": args.target, "component": args.component,
        "current": {"version": old_version, "sourceCommitClaim": current["sourceCommitClaim"],
                    "receiptSHA256": current_sha},
        "candidate": {"version": new_version, "sourceCommitClaim": candidate["sourceCommitClaim"],
                      "receiptSHA256": candidate_sha, "staticReceiptRecomputed": True},
        "dependencies": {"expectedPins": new_pins, "externalVCRuntimePrerequisiteDLLs": new_requirements,
                         "runtimeAvailability": "unchecked"},
        "capture": observed,
        "rollback": {"sourceTreeRehashed": True, "files": originals, "backupCreated": False,
                     "restoreTested": False, "userProjectsAndSettings": "not_in_scope"},
        "executionPolicy": {"updateAuthorized": False, "automaticUpdates": False,
                            "publisherTrust": "verifier_not_configured",
                            "blockingRequirements": ["independent_publisher_trust",
                                                     "verified_backup_and_restore",
                                                     "fresh_native_capture_interlock",
                                                     "explicit_human_confirmation"]},
        "distribution": "blocked",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", required=True, choices=TARGETS)
    parser.add_argument("--component", required=True, choices=("desktop", "cli"))
    for arg in ("current-tree", "candidate-tree", "current-receipt", "candidate-receipt", "activity"):
        parser.add_argument("--" + arg, required=True, type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(plan(args), indent=2, sort_keys=True))
        return 0
    except (pf.Rejected, OSError, ValueError, RuntimeError) as exc:
        reason = str(exc) if isinstance(exc, pf.Rejected) else "unreadable_or_invalid"
        print(json.dumps({"error": reason, "updateAuthorized": False, "distribution": "blocked"}),
              file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
