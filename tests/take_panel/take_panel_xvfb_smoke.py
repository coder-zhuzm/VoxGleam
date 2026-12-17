"""Actual mouse/keyboard fixture check; no system audio. Xvfb must be local,
explicitly authenticated, and dedicated to this test. Only write to OUTPUT.
Usage: take_panel_xvfb_smoke.py FIXTURE OUTPUT [--disk-limit]
"""
import ctypes as c
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
import wave

exe, output = (Path(x).resolve() for x in sys.argv[1:3])
disk_limit = sys.argv[3:] == ["--disk-limit"]
assert len(sys.argv) == (4 if disk_limit else 3)
assert re.fullmatch(r"(?:127\.0\.0\.1)?:\d{2,4}", os.environ.get("DISPLAY", ""))
assert Path(os.environ["XAUTHORITY"]).is_file()
output.mkdir(parents=True, exist_ok=True)
takes = Path(tempfile.mkdtemp(dir=output, prefix="takes-"))
log_path = output / ("disk-fixture.log" if disk_limit else "fixture.log")


def verify_receipts():
    root = Path(tempfile.mkdtemp(dir=output, prefix="receipts-"))
    subprocess.run([str(exe), str(root), "--receipts"], check=True, timeout=20)
    # Neither the invalid second take nor either abandoned start may publish.
    extra = root / "opt-in"
    assert extra.is_dir()
    folders = sorted((p for p in root.iterdir() if p != extra),
                     key=lambda p: int(p.name.rsplit("-", 1)[1]))
    assert len(folders) == 3 and all(p.name.startswith("Take-") for p in folders)
    assert [int(p.name.rsplit("-", 1)[1]) for p in folders] == [1, 3, 4]
    hi, lo = 8388607, -8388608
    for folder, frames, taps in (
        (folders[0], 48000, {"raw": [hi, lo, hi], "dry": [lo, lo],
                             "wet": [hi, hi, 0, hi], "mix": [lo] * 4}),
        (folders[1], 128, {"raw": [hi, lo]}),
        (folders[2], 128, {"raw": [hi, lo], "dry": [], "wet": [], "mix": [hi]}),
    ):
        assert {p.name for p in folder.iterdir()} == {s + ".wav" for s in taps}
        for stem, expected in taps.items():
            with wave.open(str(folder / (stem + ".wav")), "rb") as f:
                assert f.getframerate() == 48000 and f.getnframes() == frames
                assert f.getsampwidth() == 3 and f.getnchannels() == (2 if stem in ("wet", "mix") else 1)
                head = f.readframes(128)
                prefix = b"".join(v.to_bytes(3, "little", signed=True) for v in expected)
                assert head == prefix.ljust(128 * f.getnchannels() * 3, b"\0")
    print("PASS published receipts: exact stem sets, frame counts and first PCM24 blocks")


if not disk_limit:
    verify_receipts()

x = c.CDLL("libX11.so.6")
xt = c.CDLL("libXtst.so.6")
for lib, name, args, out in (
    (x, "XOpenDisplay", [c.c_char_p], c.c_void_p),
    (x, "XCloseDisplay", [c.c_void_p], c.c_int),
    (x, "XSetInputFocus", [c.c_void_p, c.c_ulong, c.c_int, c.c_ulong], c.c_int),
    (x, "XSync", [c.c_void_p, c.c_int], c.c_int),
    (x, "XStringToKeysym", [c.c_char_p], c.c_ulong),
    (x, "XKeysymToKeycode", [c.c_void_p, c.c_ulong], c.c_ubyte),
    (xt, "XTestFakeMotionEvent", [c.c_void_p, c.c_int, c.c_int, c.c_int, c.c_ulong], c.c_int),
    (xt, "XTestFakeButtonEvent", [c.c_void_p, c.c_uint, c.c_int, c.c_ulong], c.c_int),
    (xt, "XTestFakeKeyEvent", [c.c_void_p, c.c_uint, c.c_int, c.c_ulong], c.c_int),
):
    fn = getattr(lib, name)
    fn.argtypes, fn.restype = args, out

with log_path.open("w", encoding="utf-8") as log:
    proc = subprocess.Popen([str(exe), str(takes)] + (["--disk-limit"] if disk_limit else []),
                            stdout=log, stderr=subprocess.STDOUT)
    dpy = x.XOpenDisplay(None)

    def wait(f, subject):
        end = time.monotonic() + 8
        while proc.poll() is None and time.monotonic() < end:
            if value := f():
                return value
            time.sleep(.018)
        raise AssertionError(f"{subject}\n{log_path.read_text()}")

    def state(*parts):
        def match():
            lines = log_path.read_text().splitlines()
            if lines and all(s in lines[-1] for s in parts):
                return lines[-1]
        return wait(match, parts)

    def window():
        tree = subprocess.check_output(["xwininfo", "-root", "-tree"], text=True)
        return re.search(r'(0x[0-9a-f]+)\s+"VoxGleam take output fixture"', tree)

    def origin():
        rect = subprocess.check_output(["xwininfo", "-id", wid], text=True)
        return [int(re.search(fr"Absolute upper-left {axis}:\s+(-?\d+)", rect)[1]) for axis in "XY"]

    def sync(delay=.06):
        x.XSync(dpy, 0)
        time.sleep(delay)

    def click(px, py, delay=.06):
        ox, oy = origin()
        assert xt.XTestFakeMotionEvent(dpy, -1, ox + px, oy + py, 0)
        sync(.02)
        assert xt.XTestFakeButtonEvent(dpy, 1, 1, 0)
        assert xt.XTestFakeButtonEvent(dpy, 1, 0, 0)
        sync(delay)

    def key(s):
        code = x.XKeysymToKeycode(dpy, x.XStringToKeysym(s.encode()))
        assert code, s
        assert xt.XTestFakeKeyEvent(dpy, code, 1, 0)
        assert xt.XTestFakeKeyEvent(dpy, code, 0, 0)
        sync()

    def pic(name):
        subprocess.run(["import", "-window", wid, str(output / (name + ".png"))], check=True)

    def verify(row, folder):
        frames = int(re.search(r"frames=(\d+)", row)[1])
        a, b = map(int, re.search(r"range=(\d+):(\d+)", row).groups())
        assert a >= (1 << 35) and b - a == frames and frames >= 256 and frames % 256 == 0
        for name, values in {
            "raw": [(-3145728, 17, -6291456)],
            "dry": [(-1048576, 21, -4194304)],
            "wet": [(524288, 21, 2097152), (1048576, 21, 1048576)],
            "mix": [(3670016, 21, 5242880), (1048576, 21, 1048576)],
        }.items():
            path = folder / (name + ".wav")
            with wave.open(str(path), "rb") as f:
                assert f.getsampwidth() == 3 and f.getnchannels() == len(values)
                assert f.getnframes() == frames and f.getframerate() == 48000
                data = f.readframes(frames)
            for channel, (value, peak_at, peak) in enumerate(values):
                stride = 3 * len(values)
                stream = [int.from_bytes(data[i:i+3], "little", signed=True)
                          for i in range(channel * 3, len(data), stride)]
                assert len(stream) == frames
                assert all(sample == (peak if i % 256 == peak_at else value)
                           for i, sample in enumerate(stream)), (name, channel)
        print(f"verified actual WAV: {frames} frames, exact device range {a}:{b}, four PCM24 taps")

    try:
        assert dpy
        wid = wait(window, "native fixture window")[1]
        x.XSetInputFocus(dpy, int(wid, 16), 1, 0)
        sync()
        state("ready=0", "record=0", "tracks=1000")
        state("checkpoint=0:0")
        click(491, 83)  # missing lease cannot opt in
        click(50, 250)  # disabled record button
        assert not list(takes.iterdir())
        pic("00-disabled" if not disk_limit else "disk-disabled")

        click(248, 42)
        state("ready=1", "record=1", "checkpoint=1:0", "monitor=0.000", "stream=0.000")
        click(123, 120)
        click(705, 120)
        click(123, 168)
        state("monitor=0.625", "stream=0.625")
        if disk_limit:
            click(50, 250)
            state("写盘失败 · 未保存", "frames=0", "stream=0.625", "ready=1")
            assert not list(takes.iterdir())
            pic("disk-failed")
            print("PASS JUCE native: real short-write shown, no published take, stream unaffected")
        else:
            click(368, 211)
            state("tracks=1100", "focus=take.track.1")
            key("Tab")
            state("focus=take.track.2")
            key("space")
            state("tracks=1110")
            key("Tab")
            state("focus=take.track.3")
            key("space")
            state("tracks=1111")
            click(50, 250)
            state("phase=2", "录音中", "monitor=0.625", "stream=0.625")
            click(705, 120)
            state("phase=2", "monitor=0.250", "stream=0.625")
            pic("01-recording-monitor-isolated")
            click(50, 250)
            row = state("phase=0", "分轨已保存", "monitor=0.250", "stream=0.625")
            verify(row, takes / "take-1")
            assert not (takes / "take-1/take.checkpoint").exists()
            pic("02-saved")

            click(491, 83)
            state("checkpoint=1:1")
            click(50, 250)
            state("phase=2", "录音中", "checkpoint=0:0")
            time.sleep(1.10)
            click(50, 250)
            row = state("phase=0", "分轨已保存", "checkpoint=1:0")
            opted = takes / "take-2"
            verify(row, opted)
            first, end = map(int, re.search(r"range=(\d+):(\d+)", row).groups())
            record = (opted / "take.checkpoint").read_text(encoding="ascii").splitlines()
            assert record[2:5] == ["rate 48000", f"first {first}", f"frames {end-first}"]
            assert first >= 1 << 35 and end-first >= 48000
            for line in record[5:-1]:
                _, name, channels, extent, digest = line.split()
                pcm = (opted / name).read_bytes()[44:44 + int(extent)]
                assert len(pcm) == (end-first)*int(channels)*3 and hashlib.sha256(pcm).hexdigest() == digest
            assert record[-1] == "seal " + hashlib.sha256(
                ("\n".join(record[:-1]) + "\n").encode("ascii")).hexdigest()
            assert not (opted / "take.checkpoint.pending").exists()

            click(491, 83)
            state("checkpoint=1:1")
            click(50, 250)
            state("phase=2", "录音中", "checkpoint=0:0")
            click(351, 42)
            state("ready=0", "record=0", "phase=0", "录音掉帧 · 未保存",
                  "checkpoint=0:0", "monitor=0.000", "stream=0.000")
            assert sorted(p.name for p in takes.iterdir()) == ["take-1", "take-2"]
            pic("03-drop")

            click(248, 42)
            state("ready=1", "record=1", "checkpoint=1:0", "monitor=0.000", "stream=0.000")
            click(123, 168)
            state("stream=0.625")
            click(460, 42)
            click(50, 250)
            state("写入队列满 · 未保存", "phase=0", "frames=0", "stream=0.625")
            assert sorted(p.name for p in takes.iterdir()) == ["take-1", "take-2"]
            pic("04-queue-full")
            print("PASS JUCE native: mouse/keyboard track selection, start/stop, ear isolation, "
                  "exact PCM24, frame-drop gate, queue failure and explicit re-arm")
            print("PASS JUCE native: explicit one-take checkpoint opt-in, sealed source stamp and PCM SHA-256, "
                  "default off after start and after disconnect")
    finally:
        if dpy:
            x.XCloseDisplay(dpy)
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
