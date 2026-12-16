"""Release review draft only. Default --plan performs no HTTP. Never publishes, updates, or deletes."""
import argparse
import hashlib
import http.client
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import urllib.parse
from contextlib import ExitStack

REPO = "coder-zhuzm/VoxGleam"
SOURCE = "ec56bf720aa6304f474286b54cef6cde38709f45"
REF = "refs/heads/mac-acceptance-draft-only"
WORKFLOW = ".github/workflows/vox-macos-acceptance-draft.yml"
REVIEW_HELPER = "ops-review/macos-acceptance/draft_only.py"
REVIEW_BUILD = "ops-review/macos-acceptance/build-mac-acceptance.sh"
TAG_PREFIX = "acceptance-macos27-arm64-" + SOURCE[:12] + "-"
API = f"/repos/{REPO}"
METER = "67b33abe1558160ed76ada1322329b0e9e058b02"
JUCE = "d6181bde38d858c283c3b7bf699ce6340c050b5d"
SHA = re.compile(r"[0-9a-f]{64}", re.ASCII)
NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9.-]{0,123}", re.ASCII)
CONTENT_TYPES = {
    "binary": "application/zip", "corresponding-source": "application/gzip",
    "receipt": "application/json", "checksums": "text/plain",
}
LIMIT = 256 * 1024 * 1024


class Refused(Exception):
    pass


def need(flag, label):
    if not flag:
        raise Refused(label)


def opened(stack, local):
    fd = os.open(local, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC | os.O_NONBLOCK)
    try:
        handle = os.fdopen(fd, "rb")
    except BaseException:
        os.close(fd)
        raise
    stack.enter_context(handle)
    s = os.fstat(handle.fileno())
    need(stat.S_ISREG(s.st_mode) and s.st_nlink == 1 and 0 < s.st_size <= LIMIT,
         "Only bounded private regular files")
    return handle, s.st_size


def digest(stream):
    stream.seek(0)
    h = hashlib.sha256()
    while buf := stream.read(1024 * 1024):
        h.update(buf)
    stream.seek(0)
    return h.hexdigest()


def json_file(stream, size):
    need(size <= 262144, "JSON too large")
    stream.seek(0)
    result = json.load(stream)
    stream.seek(0)
    need(isinstance(result, dict), "Expected JSON object")
    return result


def load_intent(stack, manifest, intended_hash, root):
    need(SHA.fullmatch(intended_hash), "Expected independent approved manifest SHA")
    manifest_file, count = opened(stack, manifest)
    need(digest(manifest_file) == intended_hash, "Approved manifest digest mismatch")
    m = json_file(manifest_file, count)
    need(set(m) == {"repo", "source", "tag", "gate", "assets"} and
         m["repo"] == REPO and m["source"] == SOURCE, "Incorrect target or source")
    need(isinstance(m["tag"], str) and m["tag"].startswith(TAG_PREFIX) and
         re.fullmatch(r"[a-z0-9-]{1,29}", m["tag"][len(TAG_PREFIX):]),
         "Acceptance tag must be a new review-specific suffix")
    need(m["gate"] == {"audience": "approved_repository_push_users_only",
                      "license_and_corresponding_source": "approved",
                      "native_zip_roundtrip": "verified"},
         "Audience/license/native acceptance decision is incomplete")
    need(isinstance(m["assets"], dict) and set(m["assets"]) == set(CONTENT_TYPES),
         "Exactly four approved assets")
    need(root.is_absolute() and root.is_dir() and root.resolve() == root,
         "Use a canonical controlled scratch input directory")
    accepted = {}
    for role, entry in m["assets"].items():
        need(isinstance(entry, dict) and set(entry) == {"filename", "sha256", "bytes"},
             "Invalid asset record")
        filename = entry["filename"]
        need(isinstance(filename, str) and NAME.fullmatch(filename) and
             all(filename.casefold() != v[0].casefold() for v in accepted.values()),
             "Unsafe or duplicate filename")
        suffix_ok = {"binary": filename.endswith(".zip") and "macos27-arm64" in filename,
                     "corresponding-source": filename.endswith(".tar.gz") and "source" in filename,
                     "receipt": filename == "stage-receipt.json", "checksums": filename == "SHA256SUMS"}
        need(suffix_ok[role] and
             (role not in ("binary", "corresponding-source") or SOURCE[:12] in filename) and
             type(entry["bytes"]) is int and isinstance(entry["sha256"], str) and
             SHA.fullmatch(entry["sha256"]), "Wrong asset identity")
        stream, size = opened(stack, root / filename)
        need(size == entry["bytes"] and digest(stream) == entry["sha256"], "Asset differs from review")
        accepted[role] = (filename, entry["sha256"], size, stream)
    _, _, size, receipt = accepted["receipt"]
    r = json_file(receipt, size)
    checked = r.get("macBundlePolicy") or {}
    need(r.get("target") == "macos27-arm64" and r.get("sourceCommitClaim") == SOURCE and
         r.get("staticChecks") == "passed" and r.get("distribution") == "blocked" and
         r.get("vst3") == r.get("cli") == "not_included" and
         r.get("expectedDependencyCommits") == {"Juce": JUCE, "Ebur128": METER} and
         checked.get("meterLoadPath") == "@loader_path/../Frameworks/libebur128.1.dylib" and
         checked.get("meterDigestMatchesExpected") is True, "Wrong frozen Mac stage receipt")
    checksum = accepted["checksums"]
    need(checksum[2] <= 4096, "Checksum file too large")
    expected = {
        f"{sha}  {name}" for role, (name, sha, _, _) in accepted.items() if role != "checksums"
    }
    lines = checksum[3].read().decode("ascii").splitlines()
    checksum[3].seek(0)
    need(len(lines) == len(expected) and set(lines) == expected, "SHA256SUMS does not attest these inputs")
    return m["tag"], accepted


class GitHub:
    def __init__(self, token):
        self.token = token

    def request(self, verb, host, path, want, *, body=None, size=None,
                kind=None, authenticated=True, asset_bytes=False):
        need(verb in {"GET", "POST"} and host in {"api.github.com", "uploads.github.com"} and
             (path == API or path.startswith(API + "/")), "Operation outside this repository")
        need(authenticated or verb == "GET", "Unauthenticated write prohibited")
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
        need(isinstance(listed, list) and all(isinstance(x, dict) and x.get("tag_name") != tag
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


def full_git_sha(value):
    return isinstance(value, str) and re.fullmatch(r"[0-9a-f]{40}", value) is not None and value != "0"*40


def local_git(root, *args):
    need(root is not None and root.is_absolute() and root.resolve() == root and root.is_dir(),
         "Expected a canonical local checkout")
    no_override = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    result = subprocess.run(["git", "--no-replace-objects", "-C", str(root), *args],
                            check=True, capture_output=True, env=no_override, timeout=20)
    need(len(result.stdout) <= 1024*1024, "Unexpected Git tree response")
    return result.stdout


def validate_delivery_context(expected_delivery, expected_parent, delivery_checkout):
    before_ref = os.environ.get("GITHUB_REF")
    event_name = os.environ.get("GITHUB_EVENT_NAME")
    after = os.environ.get("GITHUB_SHA")
    need(os.environ.get("GITHUB_REPOSITORY") == REPO and before_ref == REF and
         event_name in {"push", "workflow_dispatch"} and full_git_sha(after) and after != SOURCE,
         "Expected exact repository, isolated branch and delivery event")
    if event_name == "workflow_dispatch":
        need(expected_parent is None and full_git_sha(expected_delivery) and after == expected_delivery,
             "Dispatch needs independently approved delivery commit")
        return after

    need(expected_delivery is None and full_git_sha(expected_parent) and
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
    need(local_git(delivery_checkout, "show", f"{expected_parent}:{REVIEW_BUILD}"),
         "Pinned parent package recipe is missing")
    return after


def execute(stack, tag, assets, journal, expected_delivery, expected_parent, delivery_checkout, source_checkout):
    verified_delivery = validate_delivery_context(expected_delivery, expected_parent, delivery_checkout)
    need(local_git(source_checkout, "rev-parse", "HEAD").decode("ascii").strip() == SOURCE,
         "Native product checkout must still be the approved exact source SHA")
    need(journal is not None and journal.is_absolute() and journal.parent.resolve() == journal.parent and
         stat.S_IMODE(journal.parent.stat().st_mode) & 0o077 == 0, "Journal must be a new file in private scratch")
    token = os.environ.get("GH_TOKEN", "")
    need(bool(token) and "\r" not in token and "\n" not in token, "Missing job-local GitHub token")
    g = GitHub(token)
    # Never fall back to another token, target, auto-publish, or retries.
    verify_audience(g)
    no_existing(g, tag)
    base = g.request("GET", "api.github.com", f"{API}/commits/{SOURCE}", 200)
    need(base.get("sha") == SOURCE, "Exact source commit no longer confirmed")
    fd = os.open(journal, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
    log = stack.enter_context(os.fdopen(fd, "w"))
    def record(state):
        log.write(json.dumps(state, separators=(",", ":")) + "\n")
        log.flush()
        os.fsync(log.fileno())
    record({"phase": "attempt", "tag": tag, "source": SOURCE, "delivery_commit": verified_delivery})
    payload = json.dumps({
        "tag_name": tag, "target_commitish": SOURCE,
        "name": "VoxGleam macOS 27 Apple Silicon acceptance (draft only)",
        "body": "Controlled acceptance. No Developer ID/notarization or public distribution claim.",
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
    print("Verified unpublished draft and anonymous denial. Review controlled journal before any handoff.")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--manifest", type=Path, required=True)
    p.add_argument("--approved-manifest-sha", required=True)
    p.add_argument("--asset-dir", type=Path, required=True)
    p.add_argument("--execute", action="store_true")
    p.add_argument("--journal", type=Path)
    p.add_argument("--expected-delivery-commit",
                   help="Independent, approval-bound commit for the isolated workflow, not the built app SHA")
    p.add_argument("--expected-delivery-parent", help="Independent reviewed parent for push-only delivery")
    p.add_argument("--delivery-checkout", type=Path, help="Delivery checkout at event after SHA, depth >= 2")
    p.add_argument("--source-checkout", type=Path, help="Native product checkout fixed to approved source")
    a = p.parse_args()
    try:
        with ExitStack() as stack:
            tag, assets = load_intent(stack, a.manifest, a.approved_manifest_sha, a.asset_dir)
            if a.execute:
                execute(stack, tag, assets, a.journal, a.expected_delivery_commit, a.expected_delivery_parent,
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
