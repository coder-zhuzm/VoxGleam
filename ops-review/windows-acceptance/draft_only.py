"""Controlled draft gate; no network in default local verification mode."""
import argparse
import hashlib
import http.client
import json
import os
from pathlib import Path
import re
import sys
import urllib.parse
from contextlib import ExitStack

from plan_only import (REPO, SOURCE, REF, WORKFLOW, REVIEW_HELPER, TAG_PREFIX, API, CONTENT_TYPES, FILES,
                       Refused, need, load_intent, digest, local_git, full_git_sha, check_native)


class GitHub:
    def __init__(self, token):
        self.token = token

    def request(self, verb, host, path, want, *, body=None, size=None,
                kind=None, authenticated=True, asset_bytes=False):
        need(verb in {"GET", "POST"} and host in {"api.github.com", "uploads.github.com"} and
             (path == API or path.startswith(API + "/")), "Operation outside this repository")
        need(authenticated or verb == "GET", "Unauthenticated write prohibited")
        if verb == "POST":
            need(want == 201 and authenticated, "Only a fresh draft or asset can be created")
            if host == "api.github.com":
                need(path == API+"/releases" and kind == "application/json" and isinstance(body,bytes),
                     "Only a new draft is allowed")
                intent = json.loads(body)
                need(intent.get("draft") is True and intent.get("target_commitish") == SOURCE and
                     intent.get("prerelease") is False and intent.get("make_latest") == "false" and
                     intent.get("tag_name") == TAG_PREFIX + os.environ["GITHUB_RUN_ID"],
                     "Draft creation gate rejected")
            else:
                need(re.fullmatch(re.escape(API) + r"/releases/[1-9][0-9]*/assets\?name=[A-Za-z0-9.-]+",path)
                     and path.split("?name=")[-1] in FILES.values(), "Only the four named assets are allowed")
        con = http.client.HTTPSConnection(host, timeout=90)
        hdr = {"Accept": "application/octet-stream" if asset_bytes else "application/vnd.github+json",
               "X-GitHub-Api-Version": "2026-03-10", "User-Agent": "VoxGleam-Draft-Only",
               "Cache-Control": "no-cache"}
        if authenticated:
            hdr["Authorization"] = "Bearer " + self.token
        if size is not None:
            hdr["Content-Type"] = kind
            hdr["Content-Length"] = str(size)
        try:
            # http.client handles TLS and does not follow redirects.
            con.request(verb, path, body, hdr)
            res = con.getresponse()
            need(res.status == want, f"Unexpected GitHub status {res.status}; stop and inspect")
            if want == 404:
                return None
            data = res.read(2 * 1024 * 1024 + 1)
            need(len(data) <= 2 * 1024 * 1024, "Oversized GitHub response")
            return json.loads(data)
        finally:
            con.close()


def verify_audience(g):
    meta = g.request("GET", "api.github.com", API, 200)
    owner = meta.get("owner") if isinstance(meta, dict) else None
    need(isinstance(owner, dict) and owner.get("login") == "coder-zhuzm" and
         owner.get("type") == "User" and type(owner.get("id")) is int and owner["id"] > 0 and
         meta.get("full_name") == REPO and meta.get("default_branch") == "main",
         "Could not verify the expected repository owner")
    elevated = ("push", "maintain", "admin")
    for page in range(1, 21):
        rows = g.request("GET", "api.github.com",
                         f"{API}/collaborators?affiliation=all&per_page=100&page={page}", 200)
        need(isinstance(rows, list), "Incomplete collaborator response")
        for row in rows:
            name = row.get("login") if isinstance(row, dict) else None
            permissions = row.get("permissions") if isinstance(row, dict) else None
            need(isinstance(name, str) and bool(name) and isinstance(permissions, dict) and
                 all(type(permissions.get(key)) is bool for key in elevated),
                 "Collaborator permissions are unknown")
            if any(permissions[key] for key in elevated):
                need(name == "coder-zhuzm" and row.get("id") == owner["id"],
                     "At least one repository writer is outside the approved audience")
        if len(rows) < 100:
            # Personal owner status is verified above; empty collaborators is OK.
            return
    raise Refused("Could not finish collaborator pagination")

def no_existing(g, tag):
    g.request("GET", "api.github.com", f"{API}/git/ref/tags/{tag}", 404)
    for page in range(1, 21):
        listed = g.request("GET", "api.github.com", f"{API}/releases?per_page=100&page={page}", 200)
        need(isinstance(listed, list) and all(isinstance(x, dict) and not str(x.get("tag_name","")).startswith(TAG_PREFIX)
                                              for x in listed), "Release or draft already exists")
        if len(listed) < 100:
            return
    raise Refused("Cannot disprove a duplicate draft")


def ensure_draft(row, rid, tag):
    need(isinstance(row, dict) and row.get("id") == rid and row.get("tag_name") == tag and
         row.get("target_commitish") == SOURCE and row.get("draft") is True and
         row.get("prerelease") is False and row.get("published_at") is None and
         row.get("upload_url") ==
         f"https://uploads.github.com{API}/releases/{rid}/assets{{?name,label}}",
         "No fresh proof this is the exact unpublished draft")


def validate_delivery_context(expected_parent, delivery_checkout):
    before_ref = os.environ.get("GITHUB_REF")
    event_name = os.environ.get("GITHUB_EVENT_NAME")
    after = os.environ.get("GITHUB_SHA")
    need(os.environ.get("GITHUB_REPOSITORY") == REPO and before_ref == REF and
         event_name == "push" and full_git_sha(after) and after != SOURCE,
         "Expected exact repository, isolated branch and delivery event")
    need(os.environ.get("GITHUB_ACTOR") == "coder-zhuzm" and os.environ.get("GITHUB_RUN_ATTEMPT") == "1",
         "First owner-initiated run required")
    need(full_git_sha(expected_parent) and
         expected_parent not in (after, SOURCE), "Push requires reviewed non-executable-workflow parent pin")
    event_path = Path(os.environ.get("GITHUB_EVENT_PATH", ""))
    need(event_path.is_absolute() and event_path.is_file() and event_path.stat().st_size <= 4*1024*1024,
         "Missing or invalid GitHub push event envelope")
    envelope = json.loads(event_path.read_bytes())
    repo = envelope.get("repository") if isinstance(envelope, dict) else None
    need(isinstance(repo, dict) and repo.get("full_name") == REPO and
         envelope.get("ref") == REF and envelope.get("before") == expected_parent and
         full_git_sha(envelope.get("after")) and envelope["after"] == after and
         envelope.get("deleted") is False and envelope.get("created") is False and
         envelope.get("forced") is False, "Push does not extend the independently reviewed parent")

    # Verify a full two-commit slice. The delivery commit may only add this
    # one executable workflow. Helpers and package recipe use reviewed parent bytes.
    parents = local_git(delivery_checkout, "show", "-s", "--format=%H %P", after).decode("ascii").strip()
    need(parents == f"{after} {expected_parent}" and
         local_git(delivery_checkout, "rev-parse", "HEAD").decode("ascii").strip() == after,
         "Delivery checkout does not match the single reviewed Git parent")
    changed = local_git(delivery_checkout, "diff-tree", "--no-commit-id", "--no-renames",
                        "--name-status", "-r", expected_parent, after).decode("utf-8")
    need(changed == f"A\t{WORKFLOW}\n", "Delivery tree may only add the reviewed workflow path")
    tree = local_git(delivery_checkout, "ls-tree", after, "--", WORKFLOW).decode("ascii")
    need(re.fullmatch(r"100644 blob [0-9a-f]{40}\t" + re.escape(WORKFLOW) + r"\n", tree),
         "Expected a regular workflow blob")
    reviewed = local_git(delivery_checkout, "show", f"{expected_parent}:{REVIEW_HELPER}")
    need(reviewed and hashlib.sha256(reviewed).digest() ==
         hashlib.sha256(Path(__file__).read_bytes()).digest(), "Running helper is not the reviewed parent blob")
    for file in ("build-windows-acceptance.py","assemble-windows-licensing.py","window-smoke.ps1",
                 "make-delivery-manifest.py","plan_only.py","license-inputs/AGPL-3.0.txt","license-inputs/Unicode-3.0.txt","license-inputs/libogg-COPYING.txt"):
        relative = "ops-review/windows-acceptance/"+file
        need(local_git(delivery_checkout, "show", f"{expected_parent}:{relative}") ==
             (delivery_checkout/relative).read_bytes(), "Changed package/delivery helper")
    return after


def execute(stack, tag, assets, journal, expected_parent, delivery_checkout, source_checkout):
    verified_delivery = validate_delivery_context(expected_parent, delivery_checkout)
    check_native(tag, assets, source_checkout)
    work = Path(os.environ["VOX_DRAFT_WORK"])
    need(journal == work / "handoff-journal.jsonl", "Unexpected journal")
    token = os.environ.get("GH_TOKEN", "")
    need(bool(token) and "\r" not in token and "\n" not in token, "Missing job-local GitHub token")
    g = GitHub(token)
    # Never fall back to another token, target, auto-publish, or retries.
    verify_audience(g)
    no_existing(g, tag)
    base = g.request("GET", "api.github.com", f"{API}/commits/{SOURCE}", 200)
    need(base.get("sha") == SOURCE, "Exact source commit no longer confirmed")
    log = stack.enter_context(journal.open("x",encoding="utf-8"))
    def record(state):
        log.write(json.dumps(state, separators=(",", ":")) + "\n")
        log.flush()
        os.fsync(log.fileno())
    record({"phase": "attempt", "tag": tag, "source": SOURCE, "delivery_commit": verified_delivery})
    payload = json.dumps({
        "tag_name": tag, "target_commitish": SOURCE,
        "name": "VoxGleam Windows x64 acceptance (draft only)",
        "body": "Controlled acceptance. Unsigned desktop candidate. No hardware testing, installation or public distribution claim.",
        "draft": True, "prerelease": False, "make_latest": "false", "generate_release_notes": False,
    }).encode("utf-8")
    row = g.request("POST", "api.github.com", API + "/releases", 201,
                    body=payload, size=len(payload), kind="application/json")
    rid = row.get("id")
    need(type(rid) is int and rid > 0, "Unexpected release identifier")
    record({"phase": "created", "release_id": rid, "tag": tag})
    ensure_draft(row, rid, tag)
    live = f"{API}/releases/{rid}"
    g.request("GET", "api.github.com", live, 404, authenticated=False)
    g.request("GET", "api.github.com", f"{API}/releases/tags/{tag}", 404, authenticated=False)
    verify_audience(g)
    for role in ("corresponding-source", "receipt", "checksums", "binary"):
        name, sha, size, stream = assets[role]
        current = g.request("GET", "api.github.com", live, 200)
        ensure_draft(current, rid, tag)
        existing = current.get("assets")
        need(isinstance(existing, list) and all(a.get("name") != name for a in existing),
             "Asset already exists; no replace/retry")
        verify_audience(g)
        need(digest(stream) == sha, "Approved input changed before upload")
        target = f"{live}/assets?" + urllib.parse.urlencode({"name": name})
        accepted = g.request("POST", "uploads.github.com", target, 201, body=stream, size=size,
                             kind=CONTENT_TYPES[role])
        aid = accepted.get("id")
        need(type(aid) is int and aid > 0, "Unexpected asset identifier")
        record({"phase": "asset_received", "asset_id": aid, "name": name})
        need(accepted.get("name") == name and accepted.get("state") == "uploaded" and
             accepted.get("size") == size and accepted.get("digest") == "sha256:" + sha and
             digest(stream) == sha, "Asset digest or state not confirmed")
        asset_path = f"{API}/releases/assets/{aid}"
        g.request("GET", "api.github.com", asset_path, 404, authenticated=False)
        g.request("GET", "api.github.com", asset_path, 404, authenticated=False, asset_bytes=True)
    final = g.request("GET", "api.github.com", live, 200)
    ensure_draft(final, rid, tag)
    reported = final.get("assets")
    expected = {name: (size, "sha256:" + sha) for name, sha, size, _ in assets.values()}
    need(isinstance(reported, list) and len(reported) == len(expected) and
         {a.get("name"): (a.get("size"), a.get("digest")) for a in reported} == expected and
         all(a.get("state") == "uploaded" for a in reported), "Final asset inventory not exact")
    g.request("GET", "api.github.com", live, 404, authenticated=False)
    verify_audience(g)
    record({"phase": "verified_unpublished", "release_id": rid, "tag": tag, "source": SOURCE})
    print("Verified draft and anonymous denial; compare owner-only release page before handoff.")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--manifest", type=Path, required=True)
    p.add_argument("--approved-manifest-sha", required=True)
    p.add_argument("--asset-dir", type=Path, required=True)
    p.add_argument("--execute", action="store_true")
    p.add_argument("--journal", type=Path)
    p.add_argument("--expected-delivery-parent", help="Independent reviewed parent for push-only delivery")
    p.add_argument("--delivery-checkout", type=Path, help="Delivery checkout at event after SHA, depth >= 2")
    p.add_argument("--source-checkout", type=Path, help="Native product checkout fixed to approved source")
    a = p.parse_args()
    try:
        with ExitStack() as stack:
            if a.execute:
                work = Path(os.environ["VOX_DRAFT_WORK"])
                need(a.asset_dir == work/"assets" and a.manifest == work/"manifest.json" and
                     os.environ.get("GITHUB_EVENT_NAME") == "push", "Require the native build from this push")
            tag, assets = load_intent(stack, a.manifest, a.approved_manifest_sha, a.asset_dir)
            if a.execute:
                execute(stack, tag, assets, a.journal, a.expected_delivery_parent,
                        a.delivery_checkout, a.source_checkout)
            else:
                print("Local manifest and four assets match reviewed bytes. No HTTP; not a license/access proof.")
    except Refused as exc:
        print(f"Stopped: {exc}. No automated edit, retry, deletion, or publishing.", file=sys.stderr)
        sys.exit(1)
    except Exception:
        # Reject transport, I/O and JSON errors without exposing token, response bodies, URLs or asset data.
        print("Stopped on I/O or response failure. Do not rerun blindly; check the controlled journal.", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
