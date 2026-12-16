"""Rehearse a transactional update in an owned scratch store, never an installation."""
import argparse
from contextlib import contextmanager
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import stat
import sys
import tempfile
import uuid

sys.dont_write_bytecode = True
import plan_update as release
import preflight as pf
import stage_windows as copy_io

PREFIX = "voxgleam-local-txn-"
KIND = "voxgleam-local-transaction-store"
PHASES = {
    "initialized": (0, "base", {"base"}),
    "prepared": (1, "base", {"base", "candidate"}),
    "committed": (2, "candidate", {"base", "candidate"}),
    "rolled_back": (3, "base", {"base", "candidate"}),
}


def plain_dir(path):
    pf.require(stat.S_ISDIR(pf.safe_stat(path).st_mode), "transaction_directory_required")


def checked_store(path):
    pf.require(path.name.startswith(PREFIX) and len(path.name) > len(PREFIX), "not_a_transaction_store_name")
    plain_dir(path)
    return path.resolve(strict=True)


def external(path, store):
    canonical = path.resolve(strict=True)
    pf.require(canonical != store and store not in canonical.parents
               and canonical not in store.parents, "source_overlaps_transaction_store")


def expect(actual, expected, code):
    pf.require(release.matches(expected, release.SHA256) and actual == expected, code)


def sync_dir(path):
    # Directory fsync is not portable to Windows via Python. Reopen/reverify
    # before each transition; power-loss durability is not claimed on Windows.
    if os.name != "posix":
        return
    fd = os.open(path, os.O_RDONLY | getattr(os, "O_DIRECTORY", 0))
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def copy_exact(source, destination, sha, mode=0o600):
    s = pf.safe_stat(source)
    pf.require(stat.S_ISREG(s.st_mode) and s.st_nlink == 1, "invalid_slot_source")
    copy_io.copy_file(source, destination, s, sha)
    with destination.open("rb+") as stream:
        destination.chmod(mode)
        os.fsync(stream.fileno())


@contextmanager
def lock(store):
    path = store / ".transaction-lock"
    try:
        path.mkdir(mode=0o700)
    except FileExistsError:
        raise pf.Rejected("transaction_already_locked_or_interrupted") from None
    try:
        yield
    finally:
        path.rmdir()  # Only our newly created, empty lock; no stale-lock bypass.


def journal_path(store):
    return store / "state.json"


def state_bytes(state):
    return (release.canonical(state) + "\n").encode("ascii")


def validate_state(state):
    keys = {"schema", "kind", "storeId", "target", "component", "generation", "phase", "activeSlot", "slots"}
    pf.require(set(state) == keys and type(state["schema"]) is int and state["schema"] == 1
               and state["kind"] == KIND and release.matches(state["storeId"], r"[0-9a-f]{32}")
               and state["target"] in release.TARGETS and state["component"] in ("desktop", "cli")
               and isinstance(state["phase"], str) and state["phase"] in PHASES, "invalid_transaction_state")
    generation, active, slots = PHASES[state["phase"]]
    pf.require(type(state["generation"]) is int and state["generation"] == generation
               and state["activeSlot"] == active
               and isinstance(state["slots"], dict) and set(state["slots"]) == slots, "invalid_transaction_slots")
    for record in state["slots"].values():
        pf.require(isinstance(record, dict) and set(record) == {"receiptSHA256", "version"}
                   and release.matches(record["receiptSHA256"], release.SHA256)
                   and release.matches(record["version"], release.VERSION), "invalid_transaction_slot")


def write_state(store, state, old_sha=None):
    validate_state(state)
    payload = state_bytes(state)
    fd, filename = tempfile.mkstemp(prefix=".journal-", dir=store)
    path = Path(filename)
    try:
        with os.fdopen(fd, "wb") as stream:
            stream.write(payload)
            stream.flush()
            os.fsync(stream.fileno())
        if old_sha is None:
            try:
                os.link(path, journal_path(store))
            except FileExistsError:
                raise pf.Rejected("transaction_state_already_exists") from None
        else:
            _, digest = release.load_object(journal_path(store))
            expect(digest, old_sha, "transaction_state_changed")
            # Only this tool-owned journal is replaced, never another receipt,
            # payload file, product application, or existing backup.
            os.replace(path, journal_path(store))
        try:
            sync_dir(store)
        except OSError:
            raise pf.Rejected("journal_visibility_uncertain_stop_and_inspect") from None
    finally:
        path.unlink(missing_ok=True)
    return hashlib.sha256(payload).hexdigest()


def load_state(store, expected_sha=None):
    state, digest = release.load_object(journal_path(store))
    if expected_sha is not None:
        expect(digest, expected_sha, "transaction_state_changed")
    validate_state(state)
    plain_dir(store / "slots")
    actual = {entry.name for entry in (store / "slots").iterdir()}
    expected = set(state["slots"])
    pf.require("base" in actual, "transaction_backup_missing")
    pf.require(actual == expected, "transaction_incomplete_or_unexpected_slot")
    return state, digest


def slot_paths(store, name):
    slot = store / "slots" / name
    plain_dir(slot)
    pf.require({entry.name for entry in slot.iterdir()} == {"tree", "receipt.json"}, "unexpected_or_missing_slot_entry")
    return slot / "tree", slot / "receipt.json"


def inspect_slot(store, state, name, fresh_candidate=False):
    tree, receipt_path = slot_paths(store, name)
    receipt, digest = release.load_object(receipt_path)
    record = state["slots"][name]
    expect(digest, record["receiptSHA256"], "slot_receipt_changed")
    pf.require(receipt.get("projectVersion") == record["version"], "slot_version_changed")
    details = release.receipt_info(receipt, state["target"], state["component"])
    release.rollback_inventory(tree, receipt)
    if fresh_candidate:
        release.verify_candidate(tree, receipt, state["target"], state["component"], details)
    return tree, receipt_path


def add_slot(store, name, source, receipt_path, expected_sha, target, component):
    receipt, digest = release.load_object(receipt_path)
    expect(digest, expected_sha, "source_receipt_changed")
    release.receipt_info(receipt, target, component)
    manifest = release.rollback_inventory(source, receipt)
    slot = store / "slots" / name
    slot.mkdir(mode=0o700)  # Exclusive, never overwrites a slot.
    root = slot / "tree"
    root.mkdir(mode=0o700)
    folders = {slot, root, store / "slots"}
    for relative, record in sorted(manifest.items()):
        destination = root / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        folders.update(p for p in destination.parents if p == root or root in p.parents)
        copy_exact(source / relative, destination, record["sha256"],
                   mode=0o700 if relative == pf.GUI else 0o600)
    copy_exact(receipt_path, slot / "receipt.json", digest)
    release.rollback_inventory(root, receipt)
    _, copied_sha = release.load_object(slot / "receipt.json")
    expect(copied_sha, digest, "copied_receipt_changed")
    for directory in sorted(folders, key=lambda p: (-len(p.parts), p.as_posix())):
        sync_dir(directory)
    return {"version": receipt["projectVersion"], "receiptSHA256": digest}


def init(args):
    pf.require(args.store.name.startswith(PREFIX) and len(args.store.name) > len(PREFIX),
               "not_a_transaction_store_name")
    parent = args.store.parent
    plain_dir(parent)
    store = parent.resolve(strict=True) / args.store.name
    external(args.current_tree, store)
    external(args.current_receipt, store)
    original = args.current_tree.resolve(strict=True)
    receipt_path = args.current_receipt.resolve(strict=True)
    pf.require(original not in receipt_path.parents, "receipt_inside_source_tree")
    store.mkdir(mode=0o700)
    with lock(store):
        (store / "slots").mkdir(mode=0o700)
        state = {
            "schema": 1, "kind": KIND, "storeId": uuid.uuid4().hex, "target": args.target,
            "component": args.component, "generation": 0, "phase": "initialized", "activeSlot": "base",
            "slots": {"base": add_slot(store, "base", args.current_tree, args.current_receipt,
                                       args.confirm_receipt_sha256, args.target, args.component)},
        }
        return state, write_state(store, state)


def observed_idle(path, store):
    external(path, store)
    return release.activity(path, datetime.now(timezone.utc))


def mutate(args):
    store = checked_store(args.store)
    with lock(store):
        state, sha = load_state(store, args.expect_state_sha256)
        required = {"prepare": "initialized", "commit": "prepared", "rollback": "committed"}[args.mode]
        pf.require(state["phase"] == required, "transaction_phase_mismatch")
        observed = observed_idle(args.activity, store)
        base, base_receipt = inspect_slot(store, state, "base")
        if args.mode == "prepare":
            external(args.candidate_tree, store)
            external(args.candidate_receipt, store)
            _, candidate_sha = release.load_object(args.candidate_receipt)
            expect(candidate_sha, args.confirm_receipt_sha256, "candidate_receipt_not_confirmed")
            plan = release.plan(argparse.Namespace(
                current_tree=base, current_receipt=base_receipt, candidate_tree=args.candidate_tree,
                candidate_receipt=args.candidate_receipt, activity=args.activity,
                target=state["target"], component=state["component"],
            ))
            expect(plan["candidate"]["receiptSHA256"], candidate_sha, "source_receipt_changed")
            state["slots"]["candidate"] = add_slot(
                store, "candidate", args.candidate_tree, args.candidate_receipt, candidate_sha,
                state["target"], state["component"],
            )
            inspect_slot(store, state, "candidate", fresh_candidate=True)
            state["phase"] = "prepared"
        else:
            selected = "candidate" if args.mode == "commit" else "base"
            expect(state["slots"][selected]["receiptSHA256"], args.confirm_receipt_sha256,
                   "transition_receipt_not_confirmed")
            inspect_slot(store, state, "candidate", fresh_candidate=True)
            state["activeSlot"] = selected
            state["phase"] = "committed" if args.mode == "commit" else "rolled_back"
        pf.require(observed == observed_idle(args.activity, store), "activity_observation_changed")
        state["generation"] += 1
        return state, write_state(store, state, sha)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="mode", required=True)
    first = sub.add_parser("init", help="Copy a reviewed baseline to a new scratch store")
    first.add_argument("--target", choices=release.TARGETS, required=True)
    first.add_argument("--component", choices=("desktop", "cli"), required=True)
    first.add_argument("--current-tree", type=Path, required=True)
    first.add_argument("--current-receipt", type=Path, required=True)
    prepare = sub.add_parser("prepare", help="Copy a planned candidate to the inactive sibling slot")
    prepare.add_argument("--candidate-tree", type=Path, required=True)
    prepare.add_argument("--candidate-receipt", type=Path, required=True)
    commit, rollback = sub.add_parser("commit"), sub.add_parser("rollback")
    for action in (first, prepare, commit, rollback):
        action.add_argument("--store", type=Path, required=True)
        action.add_argument("--confirm-receipt-sha256", required=True)
    for action in (prepare, commit, rollback):
        action.add_argument("--expect-state-sha256", required=True)
        action.add_argument("--activity", type=Path, required=True)
    args = parser.parse_args()
    try:
        state, digest = init(args) if args.mode == "init" else mutate(args)
        record = {
            "schema": 1, "kind": "voxgleam-local-transaction-receipt", "storeId": state["storeId"],
            "target": state["target"], "component": state["component"], "generation": state["generation"],
            "stateSHA256": digest, "phase": state["phase"], "activeSlot": state["activeSlot"],
            "slots": state["slots"], "scope": "owned_scratch_pointer_only",
            "installedApplicationChanged": False, "updateAuthorized": False, "distribution": "blocked",
        }
        print(json.dumps(record, indent=2, sort_keys=True))
        return 0
    except (pf.Rejected, OSError, ValueError, RuntimeError) as exc:
        reason = str(exc) if isinstance(exc, pf.Rejected) else "missing_or_invalid_local_input"
        print(json.dumps({"error": reason, "updateAuthorized": False, "distribution": "blocked"}),
              file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
