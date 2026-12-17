#!/usr/bin/env python3
"""Print the opt-in skill or its Codex metadata; never install or configure."""
import argparse
import sys
from pathlib import Path


def render(target: str) -> str:
    if target == "codex-policy":
        return "policy:\n  allow_implicit_invocation: false\n"
    body = Path(__file__).with_name("PROMPT.md").read_text(encoding="utf-8")
    frontend = (
        "---\n"
        "name: voxgleam-offline-advice\n"
        "description: Propose offline VoxGleam tone edits from user-pasted acoustic summaries only.\n"
    )
    if target == "claude":
        frontend += "disable-model-invocation: true\n"
    return frontend + "---\n\n" + body


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=("codex", "codex-policy", "claude"))
    sys.stdout.buffer.write(render(parser.parse_args().target).encode("utf-8"))


if __name__ == "__main__":
    main()
