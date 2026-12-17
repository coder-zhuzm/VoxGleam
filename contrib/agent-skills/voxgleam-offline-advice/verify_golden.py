#!/usr/bin/env python3
"""Check fixed synthetic handoffs against the real VoxGleam review CLI."""
import argparse
import json
import subprocess
import sys
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parent
FLAGS = ["--review-saved-stdin", "--baseline", "neutral-v1"]


def require(condition, label):
    if not condition:
        raise RuntimeError(label)


def templates() -> None:
    expected = (ROOT / "PROMPT.md").read_bytes()
    render = [sys.executable, "-B", str(ROOT / "render_skill.py")]
    for host in ("codex", "claude"):
        result = subprocess.run(render + [host], capture_output=True, check=True, timeout=5)
        metadata, body = result.stdout.split(b"---\n\n", 1)
        require(not result.stderr and body == expected, f"{host}: shared prompt changed")
        require(metadata.startswith(b"---\nname: voxgleam-offline-advice\n"), f"{host}: bad skill name")
        require((b"disable-model-invocation: true\n" in metadata) == (host == "claude"), "Claude policy")
        require(b"allowed-tools:" not in metadata and b"hooks:" not in metadata, f"{host}: unexpected authority")
    policy = subprocess.run(render + ["codex-policy"], capture_output=True, check=True, timeout=5)
    require(policy.stdout == b"policy:\n  allow_implicit_invocation: false\n" and not policy.stderr,
            "Codex policy")


def review(cli: Path) -> int:
    fixtures = json.loads((ROOT / "synthetic-golden.json").read_text(encoding="utf-8"))
    results = 0
    for case in fixtures["cases"]:
        body = case["reply"].encode("ascii")
        with tempfile.TemporaryFile(mode="w+b") as selected:
            selected.write(body)
            selected.seek(0)
            completed = subprocess.run([str(cli), *FLAGS], stdin=selected, capture_output=True, timeout=5)
            selected.seek(0)
            require(selected.read() == body, case["name"] + ": selected file changed")
        if "refused" in case:
            require(completed.returncode == 4 and not completed.stdout and
                    completed.stderr.strip() == ("Suggestion refused: " + case["refused"] + ".").encode("ascii"),
                    case["name"] + ": invalid text accepted or echoed")
        else:
            before = json.loads(body)
            require(body.startswith(b"{") and body.endswith(b"}") and
                    set(before) == {"schemaVersion", "params"} and before["schemaVersion"] == 1 and before["params"],
                    case["name"] + ": golden reply is not raw v1")
            report = {"schemaVersion": 1, "kind": "offline-suggestion-dry-run", "baseline": "neutral-v1",
                      "projectBound": False, "applied": False, "changes": case["expectedChanges"]}
            require(completed.returncode == 0 and not completed.stderr and
                    json.loads(completed.stdout) == report, case["name"] + ": wrong neutral preview")
        results += 1
    return results


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("review_cli", type=Path, help="Build output voxgleam-suggestion-review[.exe]")
    args = parser.parse_args()
    cli = args.review_cli.resolve(strict=True)
    templates()
    total = review(cli)
    print(f"PASS: Codex/Claude templates; {total} synthetic replies checked with the native offline CLI.")


if __name__ == "__main__":
    main()
