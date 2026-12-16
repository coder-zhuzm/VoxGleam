"""Native X11 click smoke. Linux provides no hardware inventory; occupied is an injected fixture."""
import ctypes as c
import os
import re
from pathlib import Path
import subprocess
import sys
import time

app, wav, artifact = (Path(a).resolve() for a in sys.argv[1:])
assert re.fullmatch(r"127\.0\.0\.1:[1-9][0-9]{0,3}", os.environ.get("DISPLAY", ""))
assert Path(os.environ["XAUTHORITY"]).is_file()
artifact.mkdir()

def get_window():
    tree = subprocess.check_output(["xwininfo","-root","-tree"], text=True)
    match = re.search(r'^\s*(0x[0-9a-f]+) "VoxGleam":', tree, re.M)
    return match.group(1) if match else None

def until(fn, process, what, seconds=10):
    end = time.monotonic() + seconds
    while time.monotonic() < end and process.poll() is None:
        value = fn()
        if value:
            return value
        time.sleep(.07)
    raise AssertionError("timed out waiting for " + what)

def click(wid, x, y):
    text = subprocess.check_output(["xwininfo","-id",wid], text=True)
    ox = int(re.search(r"Absolute upper-left X:\s+(-?\d+)",text)[1])
    oy = int(re.search(r"Absolute upper-left Y:\s+(-?\d+)",text)[1])
    x11, xtst = c.CDLL("libX11.so.6"), c.CDLL("libXtst.so.6")
    x11.XOpenDisplay.argtypes=[c.c_char_p]
    x11.XOpenDisplay.restype=c.c_void_p
    x11.XCloseDisplay.argtypes=[c.c_void_p]
    x11.XSync.argtypes=[c.c_void_p,c.c_int]
    x11.XSetInputFocus.argtypes=[c.c_void_p,c.c_ulong,c.c_int,c.c_ulong]
    xtst.XTestFakeMotionEvent.argtypes=[c.c_void_p,c.c_int,c.c_int,c.c_int,c.c_ulong]
    xtst.XTestFakeButtonEvent.argtypes=[c.c_void_p,c.c_uint,c.c_int,c.c_ulong]
    d=x11.XOpenDisplay(None)
    assert d
    try:
        x11.XSetInputFocus(d,int(wid,16),1,0)
        xtst.XTestFakeMotionEvent(d,-1,ox+x,oy+y,0)
        x11.XSync(d,0)
        time.sleep(.12)
        xtst.XTestFakeButtonEvent(d,1,1,0)
        x11.XSync(d,0)
        time.sleep(.12)
        xtst.XTestFakeButtonEvent(d,1,0,0)
        x11.XSync(d,0)
    finally:
        x11.XCloseDisplay(d)

def save(wid, name):
    time.sleep(.2)
    subprocess.check_call(["import","-window",wid,str(artifact / (name + ".png"))])

def scenario(name, occupied):
    log = artifact / (name + ".log")
    with log.open("w") as output:
        proc = subprocess.Popen([app,"--rack-occupied-smoke" if occupied else "--rack-smoke",wav],stdout=output,stderr=output)
        try:
            wid=until(get_window,proc,"native window")
            wait=lambda marker,t=10: until(lambda: marker in log.read_text(),proc,marker,t)
            wait("RACK_SOURCE 1")
            save(wid,name+"-analysis-before")
            def act(x,y,marker):
                for _ in range(3):
                    if marker in log.read_text():
                        return
                    click(wid,x,y)
                    try:
                        wait(marker,1.3)
                        return
                    except AssertionError:
                        pass
                raise AssertionError(marker+" not reached: "+log.read_text())
            state=4 if occupied else 0
            act(615,28,f"RACK_TAB rack output=0 state={state} armed=0 source=1 start=0 end=576000")
            save(wid,name)
            click(wid,1075,79) # permanently disabled Listen button
            time.sleep(.3)
            assert "armed=1" not in log.read_text() and "output=1" not in log.read_text()
            if occupied:
                assert "RACK_STATE 4 armed=0" in log.read_text()
                assert "RACK_STATE 1 " not in log.read_text()
            else:
                act(960,79,"RACK_STATE 6 armed=0") # explicit read-only Refresh → unsupported Linux
                save(wid,"linux-inventory")
            act(533,28,"RACK_TAB analysis output=0 state=0 armed=0 source=1 start=0 end=576000")
            save(wid,name+"-analysis-restored")
        finally:
            proc.terminate()
            try:
                proc.wait(5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()

scenario("disconnected",False)
scenario("occupied-synthetic",True)
print("PASS: actual Analysis ↔ Rack native clicks, explicit metadata-only scan, occupied/disconnected disarmed, original selection preserved")
