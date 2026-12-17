"""Inspect only an existing VoxGleam scratch transaction, never change its pointer.

Bind --expect-state-sha256 to an independently retained transaction receipt.
Exit 0: journal/slots agreed in this observation; 1: stop and preserve the store.
An anchored but damaged store reports each slot separately on stdout. An
unreadable/unconfirmed journal emits an error on stderr instead. No repair,
lock clearing, recovery, update or install operation is available here.
"""
import argparse
import json
import os
from pathlib import Path
import sys

sys.dont_write_bytecode = True
import plan_update as release
import preflight as pf
import transaction_update as transaction


def directory_shape(directory, known):
    names, unexpected = set(), False
    with os.scandir(directory) as listing:
        for entry in listing:
            if entry.name in known:
                names.add(entry.name)
            else:
                unexpected = True
    return names, unexpected


def inspect_slot(store, state, actual, name):
    record = state["slots"].get(name)
    if record is None:
        # Never read any receipt or payload from an incomplete copy that did
        # not enter the reviewed journal, even if it happens to look valid.
        return {"status": "untracked" if name in actual else "not_expected"}
    result = {"version": record["version"]}
    if name not in actual:
        return dict(result, status="missing")
    try:
        transaction.inspect_slot(store, state, name)
    except (pf.Rejected, OSError, ValueError, RuntimeError) as error:
        reason = str(error) if isinstance(error, pf.Rejected) else "unreadable_or_invalid_slot"
        return dict(result, status="not_verified", reason=reason)
    return dict(result, status="receipt_and_files_match")


def shape(store):
    root = directory_shape(store, {"state.json", "slots", ".transaction-lock"})
    try:
        transaction.plain_dir(store / "slots")
        return root, directory_shape(store / "slots", {"base", "candidate"})
    except (pf.Rejected, OSError):
        return root, None


def inspect(args):
    store = transaction.checked_store(args.store)
    path = transaction.journal_path(store)
    state, digest = release.load_object(path)
    transaction.expect(digest, args.expect_state_sha256, "transaction_state_changed")
    transaction.validate_state(state)
    pf.require(state["target"] != "macos27-arm64" or state["component"] == "desktop",
               "unsupported_transaction_component")
    before = shape(store)
    (seen, extra_root), slots = before
    blockers = []
    if ".transaction-lock" in seen:
        blockers.append("transaction_lock_present")
    if extra_root:
        blockers.append("unexpected_store_entries")
    slots_status = {}
    if slots is None:
        blockers.append("slot_directory_missing_or_unreadable")
        for name in ("base", "candidate"):
            slots_status[name] = {"status": "not_inspected"}
    else:
        names, unexpected = slots
        if unexpected:
            blockers.append("unexpected_slot_entries")
        for name in ("base", "candidate"):
            item = slots_status[name] = inspect_slot(store, state, names, name)
            if item["status"] not in ("not_expected", "receipt_and_files_match"):
                blockers.append(name + "_" + item["status"])

    # We never acquire or remove a lock. Guard the visible journal and layout
    # again; checks describe observed bytes and cannot reserve them for later use.
    after = shape(store)
    _, latest = release.load_object(path)
    pf.require(before == after and digest == latest, "journal_or_layout_changed_during_inspection")
    return {
        "schema": 1, "kind": "voxgleam-read-only-transaction-inspection",
        "target": state["target"], "component": state["component"], "stateSHA256": digest,
        "phase": state["phase"], "generation": state["generation"],
        "journalActiveSlot": state["activeSlot"], "slots": slots_status,
        "status": "attention_required" if blockers else "journal_and_slots_consistent",
        "blockingObservations": blockers, "restoreTested": False, "snapshotIsLease": False,
        "nextStep": "preserve_store_and_check_retained_originals" if blockers else "review_only",
        "installedApplicationChanged": False, "updateAuthorized": False, "distribution": "blocked",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--store", type=Path, required=True)
    parser.add_argument("--expect-state-sha256", required=True)
    args = parser.parse_args()
    try:
        result = inspect(args)
        print(json.dumps(result, indent=2, sort_keys=True))
        return bool(result["blockingObservations"])
    except (pf.Rejected, OSError, ValueError, RuntimeError) as error:
        reason = str(error) if isinstance(error, pf.Rejected) else "missing_or_invalid_local_input"
        print(json.dumps({"error": reason, "updateAuthorized": False, "distribution": "blocked"}),
              file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
