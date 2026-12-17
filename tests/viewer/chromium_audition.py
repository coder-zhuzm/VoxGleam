"""Opt-in Chromium file-picker smoke test using actual synthetic CLI renders; no playback."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from playwright.sync_api import expect, sync_playwright

ROOT = Path(__file__).resolve().parents[2]


def run(cli, chromium):
    with tempfile.TemporaryDirectory(prefix="vg-local-audition-proof-") as scratch:
        work = Path(scratch)
        src = work / "synthetic"
        subprocess.run([sys.executable, "-B", ROOT / "examples/make_demo.py", src], check=True)
        out = work / "audition"
        take = src / "take.wav"
        subprocess.run([cli, "audition", "--input", take, "--room", src / "room.wav",
                        "--out", out, "--seed", "42", "--goal", "clarity"], check=True)
        levels = json.loads((out / "levels.json").read_text(encoding="utf-8"))
        assert levels["schemaVersion"] == 1 and levels["sampleRateHz"] == 48000
        names = [row["file"] for row in levels["tracks"]]
        assert names == ["A.wav", "B.wav", "C.wav", "D.wav"], names
        paths = [out / name for name in ("levels.json", "reveal.json", *names)]
        original = {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in [take, *paths]}
        other = work / "replacement"
        other.mkdir()
        bad = other / "D.wav"
        bad.write_bytes(paths[-1].read_bytes()[:-1])  # different copy, never alter a render

        with sync_playwright() as playwright:
            browser = playwright.chromium.launch(headless=True, executable_path=chromium,
                                                args=["--mute-audio", "--disable-background-networking"])
            print("Chromium", browser.version)
            page = browser.new_page()
            page.route("http*://**/*", lambda request: request.abort())
            failures = []
            page.on("pageerror", lambda err: failures.append(str(err)))
            page.goto((ROOT / "apps/audition/index.html").as_uri())
            picker = page.locator("#pick")
            tracks = page.locator("#tracks button")
            status = page.locator("#status")
            player = page.locator("#audio")
            picker.set_input_files(paths)
            expect(tracks).to_have_count(4)
            expect(status).to_contain_text("已载入 4 版")
            expect(page.locator("#result li")).to_have_count(0)
            page.wait_for_function("document.querySelector('audio').readyState >= 1")
            assert player.evaluate("(a) => a.paused && a.duration === 12")
            first = player.get_attribute("src")
            tracks.nth(1).click()
            page.wait_for_function("(first) => document.querySelector('audio').src !== first "
                                   "&& document.querySelector('audio').readyState >= 1", arg=first)
            assert player.evaluate("(a) => a.paused && a.duration === 12")
            page.locator("#reveal").click()
            expect(page.locator("#result li")).to_have_count(4)

            picker.set_input_files([*paths[:-1], bad])
            expect(status).to_contain_text("D.wav")
            expect(status).to_contain_text("与本轮不符")
            expect(page.locator("#session")).to_be_hidden()
            expect(tracks).to_have_count(0)
            expect(page.locator("#result li")).to_have_count(0)
            assert not player.get_attribute("src")
            picker.set_input_files(paths)
            expect(tracks).to_have_count(4)
            expect(page.locator("#result li")).to_have_count(0)
            assert not failures, failures
            browser.close()
        assert all(hashlib.sha256(p.read_bytes()).hexdigest() == digest for p, digest in original.items())
        print("PASS: four unchanged CLI v1 renders; metadata-only switch, explicit reveal, rejected replacement and clean retry")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", required=True, type=Path)
    parser.add_argument("--chromium", help="Optional explicit local Chromium executable")
    args = parser.parse_args()
    run(args.cli.resolve(strict=True), args.chromium)
