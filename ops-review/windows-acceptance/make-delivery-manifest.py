#!/usr/bin/env python3
"""Bind the four controlled candidate assets to the exact accepted build."""
import hashlib
import plan_only as d
import json
import os
import re
from pathlib import Path

repo = "coder-zhuzm/VoxGleam"
source = "bd1e3a7418878bff782cc963106c553881c2505d"
root = Path(os.environ["VOX_DRAFT_WORK"])
d.check_directory(root)
d.check_directory(root / "assets")
d.need(root.parent == Path(os.environ["RUNNER_TEMP"]).resolve(strict=True) and
       re.fullmatch(r"vgwin-[a-z0-9_]{8}",root.name),"Expected runner scratch")
tag = "acceptance-windows-x64-" + source[:12] + "-" + os.environ["GITHUB_RUN_ID"]
files = {
    "binary": os.environ["VOX_DRAFT_BINARY"],
    "corresponding-source": os.environ["VOX_DRAFT_SOURCE_ASSET"],
    "receipt": "stage-receipt.json",
    "checksums": "SHA256SUMS",
}
d.need(files == d.FILES,"Incorrect native assets")
assets = {}
for role, name in files.items():
    p = root / "assets" / name
    d.need(p.is_file() and d.plain(p.lstat()) and p.stat().st_nlink == 1 and
           0 < p.stat().st_size <= d.LIMIT,"Only private files")
    with p.open("rb") as f:
        sha = hashlib.file_digest(f, "sha256").hexdigest()
    assets[role] = {"filename": name, "sha256": sha, "bytes": p.stat().st_size}
manifest = {
    "repo": repo, "source": source, "tag": tag,
    "gate": {
        "audience": "only_verified_owner_as_writer",
        "license_and_corresponding_source": "bundled",
        "native_zip_roundtrip": "verified",
    },
    "assets": assets,
}
target = root / "manifest.json"
with target.open("x", encoding="utf-8") as out:
    json.dump(manifest, out, sort_keys=True, separators=(",", ":"))
    out.write("\n")
print(target)
