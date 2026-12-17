"""Exercise the actual JUCE fixture using authenticated loopback X11 inputs.
Usage: scene_rack_xvfb_smoke.py FIXTURE EMPTY_OUTPUT_DIR (Xvfb already running).
"""
import ctypes as c
import os
from pathlib import Path
import re
import subprocess
import sys
import time

exe, output = (Path(x).resolve() for x in sys.argv[1:3])
labels = sys.argv[3:] == ["--labels"]
assert re.fullmatch(r"127\.0\.0\.1:\d{2,4}", os.environ.get("DISPLAY", ""))
assert Path(os.environ["XAUTHORITY"]).is_file()
output.mkdir(parents=True, exist_ok=True)
log_path = output / "fixture.log"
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
    proc = subprocess.Popen([exe] + (["--labels"] if labels else []), stdout=log, stderr=subprocess.STDOUT)
    dpy = x.XOpenDisplay(None)
    assert dpy

    def wait(f, subject):
        end = time.monotonic() + 10
        while proc.poll() is None and time.monotonic() < end:
            if value := f():
                return value
            time.sleep(.05)
        raise AssertionError(f"{subject}\n{log_path.read_text()}")

    def state(*parts):
        def match():
            lines = log_path.read_text().splitlines()
            return lines and all(s in lines[-1] for s in parts)
        wait(match, parts)

    def window():
        tree = subprocess.check_output(["xwininfo", "-root", "-tree"], text=True)
        return re.search(r'(0x[0-9a-f]+)\s+"VoxGleam scene rack fixture"', tree)

    def origin():
        rect = subprocess.check_output(["xwininfo", "-id", wid], text=True)
        return [int(re.search(fr"Absolute upper-left {axis}:\s+(-?\d+)",rect)[1]) for axis in "XY"]

    def sync():
        x.XSync(dpy, 0)
        time.sleep(.12)

    def click(px, py):
        ox, oy = origin()
        assert xt.XTestFakeMotionEvent(dpy, -1, ox + px, oy + py, 0)
        sync()
        assert xt.XTestFakeButtonEvent(dpy, 1, 1, 0)
        sync()
        assert xt.XTestFakeButtonEvent(dpy, 1, 0, 0)
        sync()

    def key(s):
        code = x.XKeysymToKeycode(dpy, x.XStringToKeysym(s.encode()))
        assert code, s
        assert xt.XTestFakeKeyEvent(dpy, code, 1, 0)
        assert xt.XTestFakeKeyEvent(dpy, code, 0, 0)
        sync()

    def screenshot(name):
        subprocess.run(["import", "-window", wid, str(output / f"{name}.png")], check=True)

    try:
        wid = wait(window, "native fixture window")[1]
        x.XSetInputFocus(dpy, int(wid, 16), 1, 0)
        sync()
        if labels:
            state("slots=-,-,-,-,", "lock=0", "editor=0")
            assert "default=add-disabled/editor-disabled" in log_path.read_text()
            click(630, 131)  # Explicitly open the first empty slot's menu.

            def draw_all():
                lines = [s.removeprefix("menu=") for s in log_path.read_text().splitlines()
                         if s.startswith("menu=")]
                return lines if len(lines) >= 3 else []

            names = wait(draw_all, "menu is drawn with distinct selectable labels")
            assert len(names) == 3 and "Clean Synth" in names, names
            a, b = re.findall(r"^menu=(Synthetic EQ · [0-9a-f]{8})$", log_path.read_text(), re.M)
            assert a != b and a.startswith("Synthetic EQ · 7565de") and b.startswith("Synthetic EQ · 7565de")
            key("Down")
            key("Down")
            key("Return")
            state("chosen=b", "label=" + b, "tooltip=" + b)
            click(436, 41)  # Reorder exact entries; selected slot must show the same label/digest.
            state("wrong=1", "chosen=b", "label=" + b, "tooltip=" + b)
            click(740, 41)
            state("width=552", "chosen=b", "label=" + b, "tooltip=" + b, "editor=0")
            screenshot("same-name-compact")
            print("PASS native same-name menu: default disabled, duplicate code extended, exact build chosen, stable reorder")
            sys.exit(0)

        state("slots=1a,2a,-,-,", "lock=0", "editor=0")
        click(705, 131)  # Swap the first two configured slots.
        state("slots=2a,1a,-,-,", "focus=rackscene.2.bypass")
        key("space")  # Native button keyboard event.
        state("slots=2a,1b,-,-,", "focus=rackscene.2.bypass")

        click(630, 201)  # Explicit pick into slot 3.
        key("Down")
        key("Return")
        state("slots=2a,1b,1a,-,")
        click(705, 201)
        state("slots=2a,1b,-,1a,", "focus=rackscene.4.bypass")
        click(744, 236)
        state("slots=2a,1b,-,-,")

        click(525, 277)
        for ch in "airy":
            key(ch)
        state("save=1", "focus=rackscene.name")
        key("Tab")
        state("focus=rackscene.save")
        key("space")
        state("users=1", "focus=rackscene.recall", "已保存副本")
        screenshot("01-saved")
        click(230, 41)  # Encode explicit synthetic backup.
        state("backup=1")

        click(705, 131)
        state("slots=1b,2a,-,-,")
        click(436, 41)  # Keep the same display name, supply a different VST3 build.
        state("wrong=1")
        click(335, 41)  # Try restore through the real panel.
        state("slots=1b,2a,-,-,", "restore=6", "插件缺失或版本不同")
        screenshot("02-missing")
        click(324, 277)  # The saved session scene must fail closed as well.
        state("slots=1b,2a,-,-,", "插件缺失或版本不同")

        click(539, 41)
        state("lock=1", "save=0", "recall=0", "配置已锁定")
        click(640, 41)  # One owner cannot unlock the other.
        click(539, 41)
        state("lock=1")
        click(335, 41)
        state("slots=1b,2a,-,-,", "restore=1", "lock=1")
        screenshot("03-locked")
        click(640, 41)
        state("lock=0")
        click(436, 41)
        state("wrong=0")
        click(335, 41)
        state("slots=2a,1b,-,-,", "restore=0", "已恢复快照")

        click(740, 41)
        state("width=552", "editor=0")
        screenshot("04-compact")
        # Factory combo restores builtin settings, not playback.
        click(101, 277)
        key("Home")
        key("Return")
        click(211, 277)
        state("slots=-,-,-,-,", "已召回配置", "editor=0")
        print("PASS native JUCE: mouse/keyboard four slots, bypass, approved add, save, restore, identity rejection, independent transport locks, compact")
    finally:
        x.XCloseDisplay(dpy)
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
