"""Local read-only native result verification. No network or upload path."""
import argparse
import io
import gzip
import tarfile
import zipfile
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
from contextlib import ExitStack

REPO = "coder-zhuzm/VoxGleam"
SOURCE = "bd1e3a7418878bff782cc963106c553881c2505d"
REF = "refs/heads/windows-acceptance-draft-bd1e3a7"
WORKFLOW = ".github/workflows/vox-windows-acceptance-draft.yml"
REVIEW_HELPER = "ops-review/windows-acceptance/draft_only.py"
TAG_PREFIX = "acceptance-windows-x64-" + SOURCE[:12] + "-"
API = f"/repos/{REPO}"
METER = "67b33abe1558160ed76ada1322329b0e9e058b02"
JUCE = "d6181bde38d858c283c3b7bf699ce6340c050b5d"
SHA = re.compile(r"[0-9a-f]{64}", re.ASCII)
NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9.-]{0,123}", re.ASCII)
CONTENT_TYPES = {
    "binary": "application/zip", "corresponding-source": "application/gzip",
    "receipt": "application/json", "checksums": "text/plain",
}
LIMIT = 64 * 1024 * 1024
BUILD = "VoxGleam-0.1.0-windows-x64-" + SOURCE[:12] + "-desktop.zip"
SOURCES = "VoxGleam-corresponding-source-" + SOURCE[:12] + ".tar.gz"
FILES = {"binary": BUILD, "corresponding-source": SOURCES, "receipt": "stage-receipt.json", "checksums": "SHA256SUMS"}


class Refused(Exception):
    pass


def need(flag, label):
    if not flag:
        raise Refused(label)


def plain(st):
    return not getattr(st, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT and not stat.S_ISLNK(st.st_mode)


def check_directory(path):
    s = path.lstat()
    need(path.is_absolute() and plain(s) and stat.S_ISDIR(s.st_mode) and
         path.resolve(strict=True) == path, "Unexpected directory or link")


def opened(stack, local):
    check_directory(local.parent)
    before = local.lstat()
    need(plain(before) and stat.S_ISREG(before.st_mode) and before.st_nlink == 1 and
         0 < before.st_size <= LIMIT and local.resolve(strict=True) == local, "Expected bounded regular asset")
    with local.open("rb") as f:
        info = os.fstat(f.fileno())
        need(plain(info) and stat.S_ISREG(info.st_mode) and info.st_nlink == 1 and
             os.path.samestat(before, info) and before.st_size == info.st_size, "Changed asset identity")
        data = f.read(LIMIT+1)
    after = local.lstat()
    need(plain(after) and len(data) == before.st_size == after.st_size and
         os.path.samestat(before, after) and before.st_mtime_ns == after.st_mtime_ns, "Changed asset")
    # Freeze reviewed bytes before any request. No filenames are re-opened for upload.
    return stack.enter_context(io.BytesIO(data)), len(data)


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
    need(SHA.fullmatch(intended_hash), "Expected phase-bound manifest SHA")
    manifest_file, count = opened(stack, manifest)
    need(digest(manifest_file) == intended_hash, "Approved manifest digest mismatch")
    m = json_file(manifest_file, count)
    need(set(m) == {"repo", "source", "tag", "gate", "assets"} and
         m["repo"] == REPO and m["source"] == SOURCE, "Incorrect target or source")
    need(isinstance(m["tag"], str) and m["tag"].startswith(TAG_PREFIX) and
         re.fullmatch(r"[a-z0-9-]{1,29}", m["tag"][len(TAG_PREFIX):]),
         "Acceptance tag must be a new review-specific suffix")
    need(m["gate"] == {"audience": "only_verified_owner_as_writer",
                      "license_and_corresponding_source": "bundled",
                      "native_zip_roundtrip": "verified"},
         "Audience/license/native acceptance decision is incomplete")
    need(isinstance(m["assets"], dict) and set(m["assets"]) == set(CONTENT_TYPES),
         "Exactly four approved assets")
    need(root.is_absolute() and root.is_dir() and root.resolve() == root,
         "Use a canonical controlled scratch input directory")
    need({v.name for v in root.iterdir()} == set(FILES.values()), "Unexpected asset inventory")
    accepted = {}
    for role, entry in m["assets"].items():
        need(isinstance(entry, dict) and set(entry) == {"filename", "sha256", "bytes"},
             "Invalid asset record")
        filename = entry["filename"]
        need(isinstance(filename, str) and NAME.fullmatch(filename) and
             all(filename.casefold() != v[0].casefold() for v in accepted.values()),
             "Unsafe or duplicate filename")
        need(filename == FILES[role] and type(entry["bytes"]) is int and isinstance(entry["sha256"], str) and
             SHA.fullmatch(entry["sha256"]), "Wrong asset identity")
        stream, size = opened(stack, root / filename)
        need(size == entry["bytes"] and digest(stream) == entry["sha256"], "Asset differs from review")
        accepted[role] = (filename, entry["sha256"], size, stream)
    _, _, size, receipt = accepted["receipt"]
    r = json_file(receipt, size)
    policy = r.get("dependencyPolicy") or {}
    need(r.get("target") == "windows-x64" and r.get("sourceCommitClaim") == SOURCE and
         r.get("manifestKind") == "voxgleam-windows-local-stage" and r.get("schema") == 1 and
         r.get("package") == "desktop" and r.get("projectVersion") == "0.1.0" and
         r.get("desktop") == "static_checked" and r.get("distribution") == "blocked" and
         r.get("vst3") == r.get("cli") == "not_included" and
         r.get("expectedDependencyCommits") == {"Juce": JUCE, "Ebur128": METER} and
         r.get("meterSourceCommitClaim") == METER and
         policy.get("staticImportsAndDelayImports") == "checked" and
         policy.get("externalVCRuntimePrerequisiteDLLs") == [], "Wrong Windows desktop stage receipt")
    check_payloads(r, accepted)
    checksum = accepted["checksums"]
    need(checksum[2] <= 4096, "Checksum file too large")
    expected = {
        f"{sha}  {name}" for role, (name, sha, _, _) in accepted.items() if role != "checksums"
    }
    lines = checksum[3].read().decode("ascii").splitlines()
    checksum[3].seek(0)
    need(len(lines) == len(expected) and set(lines) == expected, "SHA256SUMS does not attest these inputs")
    return m["tag"], accepted


def check_payloads(receipt, assets):
    files = receipt["files"]
    need(set(files) == {"VoxGleam.exe", "ebur128.dll", "QUICKSTART.txt", "THIRD-PARTY-NOTICES.txt",
                       "LICENSE.txt", "VERSION.txt"}, "Expected exact Windows stage")
    for name, role in (("VoxGleam.exe", "desktop"), ("ebur128.dll", "meter")):
        need(files[name]["role"] == role and files[name]["format"] == "PE32+ x64" and
             files[name]["embeddedSignatureRecord"] is False, "Wrong staged PE")
    expected_exports = {"ebur128_init","ebur128_destroy","ebur128_add_frames_float",
                        "ebur128_loudness_global","ebur128_true_peak","ebur128_get_version"}
    need(set(files["ebur128.dll"]["requiredMeterExports"]) == expected_exports, "Wrong meter exports")
    binary = assets["binary"][3]
    with zipfile.ZipFile(binary) as archive:
        need(archive.namelist() == sorted(files) and not archive.comment, "Unexpected ZIP inventory")
        for item in archive.infolist():
            record = files[item.filename]
            need(item.compress_type == zipfile.ZIP_STORED and item.file_size == record["size"] and
                 not item.extra and not item.comment and stat.S_ISREG(item.external_attr >> 16) and
                 hashlib.sha256(archive.read(item)).hexdigest() == record["sha256"], "Stage/ZIP mismatch")
    binary.seek(0)
    frozen = "VoxGleam-project-source-" + SOURCE[:7] + ".tar.gz"
    license_names = ("license-inputs/AGPL-3.0.txt", "license-inputs/Unicode-3.0.txt", "license-inputs/libogg-COPYING.txt")
    expected = {frozen, "BUILD-RECIPE.txt", "SOURCE-PROVENANCE.md", "SHA256SUMS.txt",
                "assemble-windows-licensing.py", "window-smoke.ps1", *license_names}
    src = assets["corresponding-source"][3]
    contents = {}
    with tarfile.open(fileobj=src, mode="r:gz") as bundle:
        total = 0
        for part in bundle:
            need(part.isfile() and part.name in expected and part.name not in contents and
                 0 < part.size <= LIMIT, "Unexpected or repeated source entry")
            total += part.size
            need(total <= LIMIT, "Corresponding source exceeds cap")
            contents[part.name] = bundle.extractfile(part).read()
    src.seek(0)
    need(contents.keys() == expected, "Missing corresponding source")
    lines = contents["SHA256SUMS.txt"].decode("ascii").splitlines()
    need(len(lines) == 3 and set(lines) == {hashlib.sha256(contents[f]).hexdigest()+"  "+f
         for f in (frozen, "BUILD-RECIPE.txt", "SOURCE-PROVENANCE.md")}, "Source checksum mismatch")
    provenance = contents["SOURCE-PROVENANCE.md"].decode("utf-8")
    need(all(k in provenance for k in [SOURCE, JUCE, METER, hashlib.sha256(contents["BUILD-RECIPE.txt"]).hexdigest(),
         *(files[name]["sha256"] for name in ("VoxGleam.exe","ebur128.dll","LICENSE.txt","THIRD-PARTY-NOTICES.txt"))]),
         "Source provenance does not match native build")
    review = Path(__file__).resolve().parent
    for name in ("assemble-windows-licensing.py","window-smoke.ps1",*license_names,"BUILD-RECIPE.txt"):
        filename = "build-windows-acceptance.py" if name == "BUILD-RECIPE.txt" else name
        need(contents[name] == (review/filename).read_bytes(), "Unreviewed recipe or license inputs")
    with tarfile.open(fileobj=io.BytesIO(contents[frozen]),mode="r:gz") as project:
        seen = set()
        prefix = "VoxGleam-" + SOURCE[:7] + "/"
        total = 0
        for part in project:
            name = part.name
            total += part.size
            need(total <= 128*1024*1024 and len(seen) < 5000 and (part.isdir() or part.isfile()) and
                 (name.startswith(prefix) or name == prefix[:-1]) and name not in seen and
                 not any(c in name for c in ("..", chr(92), ":")), "Unexpected project member")
            seen.add(name)
        need(project.pax_headers.get("comment") == SOURCE and
             {prefix+t for t in ("LICENSE","CMakeLists.txt","apps/desktop/main.cpp","scripts/release/stage_windows.py",
                                "scripts/release/archive_candidate.py","core/analysis/meter.hpp")} <= seen,
             "Mismatched archived project revision")


def full_git_sha(value):
    return isinstance(value, str) and re.fullmatch(r"[0-9a-f]{40}", value) is not None and value != "0"*40


def local_git(root, *args):
    need(root is not None and root.is_absolute() and root.resolve() == root and root.is_dir(),
         "Expected a canonical local checkout")
    no_override = {k: v for k, v in os.environ.items() if not k.startswith("GIT_") and k != "GH_TOKEN"}
    result = subprocess.run(["git", "--no-replace-objects", "-C", str(root), *args],
                            check=True, capture_output=True, env=no_override, timeout=20)
    need(len(result.stdout) <= 1024*1024, "Unexpected Git tree response")
    return result.stdout


def check_native(tag, assets, source_checkout):
    need(local_git(source_checkout, "rev-parse", "HEAD").decode("ascii").strip() == SOURCE,
         "Native product checkout must still be the approved exact source SHA")
    work = Path(os.environ["VOX_DRAFT_WORK"])
    check_directory(work)
    need(os.name == "nt" and os.environ.get("RUNNER_OS") == "Windows" and
         os.environ.get("VOX_HOST_CLASS") == "github-hosted" and
         work.parent == Path(os.environ["RUNNER_TEMP"]).resolve(strict=True) and
         re.fullmatch(r"vgwin-[a-z0-9_]{8}",work.name)  and
         tag == TAG_PREFIX + os.environ["GITHUB_RUN_ID"], "Not a fresh isolated Windows build")
    # Independently compare the frozen git archive, not just its self-reported revision.
    src = assets["corresponding-source"][3]
    with tarfile.open(fileobj=src, mode="r:gz") as bundle:
        raw = bundle.extractfile("VoxGleam-project-source-" + SOURCE[:7] + ".tar.gz")
        with gzip.GzipFile(fileobj=raw,mode="rb") as z:
            archived = z.read(128*1024*1024+1)
    src.seek(0)
    need(len(archived)<=128*1024*1024, "Source archive too large")
    clean_env = {k:v for k,v in os.environ.items() if not k.startswith("GIT_") and k != "GH_TOKEN"}
    archive = subprocess.check_output(["git","--no-replace-objects","-C",str(source_checkout),
        "-c","core.fsmonitor=false","-c","tar.umask=0022","archive","--format=tar","--prefix=VoxGleam-"+SOURCE[:7]+"/",
        SOURCE,"LICENSE","README.md","CMakeLists.txt","apps","cmake","contracts","core","docs","examples","plugins","scripts","tests"],
        env=clean_env,timeout=45)
    need(archived == archive, "Frozen Git archive does not match source")

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source-checkout", type=Path, required=True)
    args = p.parse_args()
    need(not os.environ.get("GH_TOKEN") and not os.environ.get("GITHUB_TOKEN"), "No credentials for local checks")
    work = Path(os.environ["VOX_DRAFT_WORK"])
    manifest = work/"manifest.json"
    manifest_hash = hashlib.sha256(manifest.read_bytes()).hexdigest()
    with ExitStack() as stack:
        tag, assets = load_intent(stack,manifest,manifest_hash,work/"assets")
        check_native(tag,assets,args.source_checkout.resolve(strict=True))
    print("PASS Exact frozen Git source, recipe, PE receipt, ZIP and independent four-file checks. No upload.")


if __name__ == "__main__":
    main()
