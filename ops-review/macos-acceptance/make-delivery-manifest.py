#!/usr/bin/env python3
"""Bind the four controlled candidate assets to the exact accepted build."""
import hashlib
import json
import os
import re
from pathlib import Path

repo = "coder-zhuzm/VoxGleam"
source = "ec56bf720aa6304f474286b54cef6cde38709f45"
root = Path(os.environ["VOX_DRAFT_WORK"])
assert root.resolve() == root and root.is_dir()
tag = "acceptance-macos27-arm64-" + source[:12] + "-" + os.environ["GITHUB_RUN_ID"]
files = {
    "binary": os.environ["VOX_DRAFT_BINARY"],
    "corresponding-source": os.environ["VOX_DRAFT_SOURCE_ASSET"],
    "receipt": "stage-receipt.json",
    "checksums": "SHA256SUMS",
}
assert all(re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9.-]{0,123}", n) for n in files.values())
assets = {}
for role, name in files.items():
    p = root / "assets" / name
    assert p.is_file() and not p.is_symlink()
    with p.open("rb") as f:
        sha = hashlib.file_digest(f, "sha256").hexdigest()
    assets[role] = {"filename": name, "sha256": sha, "bytes": p.stat().st_size}
manifest = {
    "repo": repo, "source": source, "tag": tag,
    "gate": {
        "audience": "approved_repository_push_users_only",
        "license_and_corresponding_source": "approved",
        "native_zip_roundtrip": "verified",
    },
    "assets": assets,
}
target = root / "manifest.json"
with target.open("x", encoding="utf-8") as out:
    json.dump(manifest, out, sort_keys=True, separators=(",", ":"))
    out.write("\n")
print(target)
