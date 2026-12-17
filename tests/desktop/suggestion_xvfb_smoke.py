"""Real X11 keyboard/mouse smoke for suggestion_fixture.cpp, no audio.
Run in an isolated authenticated loopback Xvfb. Usage: script FIXTURE SNAPSHOT_DIR
"""
import ctypes as c
import os
from pathlib import Path
import re
import subprocess
import sys
import time

exe, folder = map(lambda s: Path(s).resolve(), sys.argv[1:])
assert re.fullmatch(r"127\.0\.0\.1:[1-9][0-9]{0,3}", os.environ.get("DISPLAY", ""))
assert Path(os.environ["XAUTHORITY"]).is_file()
folder.mkdir(parents=True, exist_ok=True)

xlib, xtest = c.CDLL("libX11.so.6"), c.CDLL("libXtst.so.6")
for lib, name, args, out in [
    (xlib, "XOpenDisplay", [c.c_char_p], c.c_void_p),
    (xlib, "XCloseDisplay", [c.c_void_p], c.c_int),
    (xlib, "XSetInputFocus", [c.c_void_p, c.c_ulong, c.c_int, c.c_ulong], c.c_int),
    (xlib, "XResizeWindow", [c.c_void_p, c.c_ulong, c.c_uint, c.c_uint], c.c_int),
    (xlib, "XSync", [c.c_void_p, c.c_int], c.c_int),
    (xlib, "XStringToKeysym", [c.c_char_p], c.c_ulong),
    (xlib, "XKeysymToKeycode", [c.c_void_p, c.c_ulong], c.c_ubyte),
    (xtest, "XTestFakeMotionEvent", [c.c_void_p, c.c_int, c.c_int, c.c_int, c.c_ulong], c.c_int),
    (xtest, "XTestFakeButtonEvent", [c.c_void_p, c.c_uint, c.c_int, c.c_ulong], c.c_int),
    (xtest, "XTestFakeKeyEvent", [c.c_void_p, c.c_uint, c.c_int, c.c_ulong], c.c_int),
]:
    fn = getattr(lib, name)
    fn.argtypes, fn.restype = args, out

with (folder / "fixture.log").open("w") as log:
    proc = subprocess.Popen([exe], stderr=log)
    dpy = xlib.XOpenDisplay(None)
    assert dpy

    def wait_for(check, label):
        deadline = time.monotonic() + 12
        while time.monotonic() < deadline and proc.poll() is None:
            if result := check():
                return result
            time.sleep(.08)
        raise AssertionError(f"{label}: {Path(log.name).read_text()}")

    def wait_state(*needles):
        def check():
            last = Path(log.name).read_text().splitlines()
            return last and all(x in last[-1] for x in needles)
        wait_for(check, needles)

    def win():
        tree = subprocess.check_output(["xwininfo", "-root", "-tree"], text=True)
        return re.search(r'(0x[0-9a-f]+)\s+"VoxGleam suggestion test"', tree)

    def snap(name):
        subprocess.run(["import", "-window", wid, str(folder / (name+".png"))], check=True)

    def sync():
        xlib.XSync(dpy, 0)
        time.sleep(.13)

    def click(x, y):
        xtest.XTestFakeMotionEvent(dpy, -1, ox+x, oy+y, 0)
        sync()
        xtest.XTestFakeButtonEvent(dpy, 1, 1, 0)
        sync()
        xtest.XTestFakeButtonEvent(dpy, 1, 0, 0)
        sync()

    def keys(*names):
        codes = [xlib.XKeysymToKeycode(dpy, xlib.XStringToKeysym(n.encode())) for n in names]
        assert all(codes)
        for code in codes:
            xtest.XTestFakeKeyEvent(dpy, code, 1, 0)
        for code in reversed(codes):
            xtest.XTestFakeKeyEvent(dpy, code, 0, 0)
        sync()

    def paste():
        click(90, 163)  # Memo pane, never directly calling its handler.
        keys("Control_L", "a")
        keys("Control_L", "v")

    try:
        wid = wait_for(win, "native JUCE window")[1]
        rect = subprocess.check_output(["xwininfo", "-id", wid], text=True)
        ox = int(re.search(r"Absolute upper-left X:\s+(-?\d+)", rect)[1])
        oy = int(re.search(r"Absolute upper-left Y:\s+(-?\d+)", rect)[1])
        xlib.XSetInputFocus(dpy, int(wid, 16), 1, 0)
        sync()
        wait_state("closed rev=1", "apply=0", "undo=0")
        click(239, 43)  # Explicitly open the suggestion panel.
        wait_state("open rev=1", "focus=suggest.input", "rows=0")
        click(330, 43)  # Local synthetic clipboard, not a model result.
        paste()
        wait_state("rev=1 hpf=0.0", "valid=1 apply=0", "focus=suggest.input")
        keys("Tab")
        wait_state("focus=suggest.validate")
        keys("space")
        wait_state("rev=1 hpf=0.0", "apply=1", "rows=4", "已校验")
        snap("01-preview")
        keys("Tab")
        wait_state("focus=suggest.apply")
        keys("Tab")
        wait_state("focus=suggest.discard")
        keys("space")
        wait_state("rev=1 hpf=0.0", "apply=0 undo=0", "rows=0", "focus=suggest.input", "已放弃预览")
        keys("Tab")
        wait_state("focus=suggest.validate")
        keys("space")
        wait_state("rev=1 hpf=0.0", "apply=1", "rows=4", "已校验")
        keys("Tab")
        wait_state("focus=suggest.apply")
        keys("space")
        wait_state("rev=2 hpf=75.0 eq=-1.25", "apply=0 undo=1", "focus=suggest.diff", "已应用")
        snap("02-applied")
        keys("Tab")
        wait_state("focus=suggest.undo")
        keys("space")
        wait_state("rev=3 hpf=0.0 eq=0.00", "apply=0 undo=0", "focus=suggest.input", "已撤回")

        click(420, 43)  # Forbidden output gain.
        paste()
        click(565, 447)
        wait_state("rev=3 hpf=0.0", "apply=0 undo=0", "不允许")
        snap("03-invalid")
        click(330, 43)
        paste()
        click(565, 447)
        wait_state("rev=3 hpf=0.0", "rows=4", "apply=1")
        click(90,163)
        keys("End")
        keys("x")
        wait_state("rev=3 hpf=0.0", "rows=0", "apply=0", "内容已变更")
        click(330,43)
        paste()
        click(565,447)
        wait_state("apply=1")
        click(615,43)  # Trusted simulated transport start.
        wait_state("rev=4", "lock=1", "apply=0", "录音中", "rows=0")
        snap("04-locked")
        click(615,43)
        wait_state("rev=5 hpf=0.0", "lock=0", "apply=0", "已解锁")
        click(510,43)
        paste()
        wait_state("rev=5 hpf=0.0", "valid=0 apply=0", "超过 4096")
        click(239,43)
        wait_state("closed rev=5 hpf=0.0", "rows=0")
        click(239,43)
        wait_state("open rev=5 hpf=0.0", "chars=0", "apply=0 undo=0")
        xlib.XResizeWindow(dpy,int(wid,16),520,440)
        sync()
        narrow=subprocess.check_output(["xwininfo","-id",wid],text=True)
        assert re.search(r"Width:\s+520\b",narrow)
        click(212,43)  # Compact fixture toolbar, sample position.
        paste()
        click(305,414)
        wait_state("rev=5 hpf=0.0", "rows=4", "apply=1")
        snap("05-compact")
        click(136,84)  # Separate discard target, even at 520 px.
        wait_state("rev=5 hpf=0.0", "apply=0 undo=0", "rows=0", "已放弃预览")
        print("PASS native JUCE: open, real clipboard, Tab/Space verify/discard/apply/undo, invalid/edited/locked/oversize, clean reopen, compact")
    finally:
        xlib.XCloseDisplay(dpy)
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
