"""Smoke the native Linux application (test build) inside authenticated loopback Xvfb.
Usage: python3 xvfb_smoke.py APP SYNTHETIC_WAV NEW_OUTPUT_DIR SCREENSHOT_DIR
Requires X11/XTest, xwininfo and ImageMagick import. No physical audio device used.
"""
import ctypes as c
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time
import struct

app, audio, dest, snapshots = map(lambda p: Path(p).resolve(), sys.argv[1:])
assert re.fullmatch(r"127\.0\.0\.1:[1-9][0-9]{0,3}", os.environ.get("DISPLAY", ""))
assert Path(os.environ["XAUTHORITY"]).is_file(), "not an isolated Xvfb"
dest.mkdir()
snapshots.mkdir(exist_ok=True)
before = hashlib.sha256(audio.read_bytes()).hexdigest()

def lookup():
    s = subprocess.check_output(["xwininfo", "-root", "-tree"], text=True)
    m = re.search(r'^\s*(0x[0-9a-f]+) "VoxGleam":', s, re.M)
    return m.group(1) if m else None

def wait_for(fn, process, context, timeout=18):
    limit = time.monotonic() + timeout
    while time.monotonic() < limit and process.poll() is None:
        found = fn()
        if found:
            return found
        time.sleep(0.08)
    raise AssertionError(f"{context} timed out, process status={process.poll()}")

def wait_log(marker, log, runner):
    wait_for(lambda: marker in Path(log.name).read_text(), runner, marker)

def screenshot(wid, name):
    subprocess.check_call(["import", "-window", wid, str(snapshots / (name + ".png"))])

def button(wid, x, y):
    msg = subprocess.check_output(["xwininfo", "-id", wid], text=True)
    ox = int(re.search(r"Absolute upper-left X:\s+(-?\d+)", msg)[1])
    oy = int(re.search(r"Absolute upper-left Y:\s+(-?\d+)", msg)[1])
    x11, xtst = c.CDLL("libX11.so.6"), c.CDLL("libXtst.so.6")
    x11.XOpenDisplay.restype = c.c_void_p
    x11.XOpenDisplay.argtypes = [c.c_char_p]
    x11.XFlush.argtypes = [c.c_void_p]
    x11.XCloseDisplay.argtypes = [c.c_void_p]
    x11.XSetInputFocus.argtypes = [c.c_void_p, c.c_ulong, c.c_int, c.c_ulong]
    x11.XSync.argtypes = [c.c_void_p, c.c_int]
    xtst.XTestFakeMotionEvent.argtypes = [c.c_void_p, c.c_int, c.c_int, c.c_int, c.c_ulong]
    xtst.XTestFakeButtonEvent.argtypes = [c.c_void_p, c.c_uint, c.c_int, c.c_ulong]
    d = x11.XOpenDisplay(None)
    assert d
    try:
        x11.XSetInputFocus(d, int(wid, 16), 1, 0)
        x11.XSync(d, 0)
        xtst.XTestFakeMotionEvent(d, -1, ox + x, oy + y, 0)
        x11.XSync(d, 0)
        time.sleep(.07)
        xtst.XTestFakeButtonEvent(d, 1, 1, 0)
        x11.XSync(d, 0)
        time.sleep(.10)
        xtst.XTestFakeButtonEvent(d, 1, 0, 0)
        x11.XSync(d, 0)
        time.sleep(.46)
    finally:
        x11.XCloseDisplay(d)

with (snapshots / "native.log").open("w") as log:
    runner = subprocess.Popen([app, "--smoke", audio, dest], stdout=log, stderr=log)
    try:
        window = wait_for(lookup, runner, "native editor")
        data = wait_for(lambda: next(dest.glob("VoxGleam-*/levels.json"), None), runner, "D1 matched session")
        levels = json.loads(data.read_text())
        report = json.loads(data.with_name("analysis.json").read_text())
        reveal = json.loads(data.with_name("reveal.json").read_text())
        assert report["selection"]["startFrame"] == 0
        assert report["selection"]["frameCount"] == levels["sampleCount"]
        assert 2 <= len(levels["tracks"]) <= 4
        assert levels["sessionId"] == reveal["sessionId"]
        assert max(x["integratedLufs"] for x in levels["tracks"]) - min(x["integratedLufs"] for x in levels["tracks"]) <= .5
        assert max(x["truePeakDbtp"] for x in levels["tracks"]) <= -1.
        for row in levels["tracks"]:
            raw = data.with_name(row["file"]).read_bytes()
            assert raw[:4] == b"RIFF" and raw[8:12] == b"WAVE"
            i = 12
            while i + 8 <= len(raw):
                tag, size = struct.unpack_from("<4sI", raw, i)
                assert i + 8 + size <= len(raw)
                if tag == b"fmt ":
                    fmt, channels, rate, _, block, bits = struct.unpack_from("<HHIIHH", raw, i + 8)
                    assert fmt in {1, 3} and channels == 1 and rate == levels["sampleRateHz"]
                    assert block == bits // 8
                if tag == b"data":
                    assert size == block * levels["sampleCount"]
                    break
                i += 8 + size + (size & 1)
            else:
                raise AssertionError("missing data chunk")
        assert hashlib.sha256(audio.read_bytes()).hexdigest() == before
        wait_log("AUDITION_UI_READY", log, runner)
        screenshot(window, "01-blind")
        # Native A/B and no-preference actions, fixed initial Workbench bounds.
        button(window, 821, 666)
        wait_log("AUDITION_LANE 1", log, runner)
        screenshot(window, "02-switch")
        button(window, 972, 666)
        wait_log("AUDITION_VOTE none", log, runner)
        screenshot(window, "03-revealed")
        assert (snapshots / "02-switch.png").read_bytes() != (snapshots / "01-blind.png").read_bytes()
        assert (snapshots / "03-revealed.png").read_bytes() != (snapshots / "02-switch.png").read_bytes()
        print(f"PASS: native window, {len(levels['tracks'])} level-matched WAVs, A/B click, no-preference click, source unchanged")
    finally:
        runner.terminate()
        try:
            runner.wait(timeout=5)
        except subprocess.TimeoutExpired:
            runner.kill()
            runner.wait()

# Separate real GUI session. Vote for an effect, reveal, then switch lanes;
# export must still use the voted preset and source selection.
second = dest.with_name(dest.name + "-chosen")
second.mkdir()
with (snapshots / "chosen.log").open("w") as log:
    runner = subprocess.Popen([app, "--smoke", audio, second], stdout=log, stderr=log)
    try:
        window = wait_for(lookup, runner, "second native editor")
        metadata = wait_for(lambda: next(second.glob("VoxGleam-*/reveal.json"), None), runner, "second session")
        tracks = json.loads(metadata.read_text())["tracks"]
        index = next(i for i, candidate in enumerate(tracks) if candidate["id"] != "dry")
        vote = tracks[index]
        lane_x = (775, 821, 868, 914)
        wait_log("AUDITION_UI_READY", log, runner)
        button(window, lane_x[index], 666)
        wait_log(f"AUDITION_LANE {index}", log, runner)
        button(window, 1068, 666)
        wait_log(f"AUDITION_VOTE {index}", log, runner)
        screenshot(window, "reveal-voted")
        switched = (index + 1) % len(tracks)
        button(window, lane_x[switched], 666)
        wait_log(f"AUDITION_LANE {switched}", log, runner)
        # Large Xvfb pointer jumps occasionally fail to dispatch to the native
        # peer without a WM. Retry only a click not observed by the UI thread.
        for _ in range(3):
            button(window, 1091, 26)
            try:
                wait_for(lambda: "AUDITION_EXPORT_CLICK" in Path(log.name).read_text(),
                         runner, "export button dispatch", timeout=1.25)
                break
            except AssertionError:
                pass
        try:
            wait_log("AUDITION_EXPORTED", log, runner)
        except AssertionError:
            screenshot(window, "export-failure")
            raise
        exported = wait_for(lambda: next(second.glob("VoxGleam-Export-*/export.json"), None), runner, "chosen export")
        export = json.loads(exported.read_text())
        assert export["choice"] == vote["id"]
        assert export["sampleCount"] == levels["sampleCount"]
        assert export["truePeakDbtp"] <= -1.
        assert exported.with_name("selected.wav").is_file()
        assert exported.with_name("preset-" + vote["id"] + ".json").is_file() == (vote["id"] != "dry")
        assert not next(dest.glob("VoxGleam-Export-*"), None)
        assert hashlib.sha256(audio.read_bytes()).hexdigest() == before
        screenshot(window, "04-chosen-export")
        print("PASS: effect vote immutable after switching lanes, rendered WAV + preset, no export for no-preference")
    finally:
        runner.terminate()
        try:
            runner.wait(timeout=5)
        except subprocess.TimeoutExpired:
            runner.kill()
            runner.wait()
