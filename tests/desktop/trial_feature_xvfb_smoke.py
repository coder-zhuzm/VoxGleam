"""Native synthetic X11 trial feature card test, no mic or network.
Usage: trial_feature_xvfb_smoke.py TEST_EXE NEW_ARTIFACT_DIR
Separate fixture, not the Workbench production path.
"""
import ctypes as c
import json
import math
import os
from array import array
from pathlib import Path
import re
import subprocess
import sys
import time
import wave

app, result=(Path(x).resolve() for x in sys.argv[1:])
assert re.fullmatch(r"127\.0\.0\.1:[1-9][0-9]{0,3}",os.environ.get("DISPLAY",""))
assert Path(os.environ["XAUTHORITY"]).is_file()
result.mkdir()
source=result/"private-name-for-fixture.wav"
with wave.open(str(source),"wb") as wav:
    wav.setparams((1,2,48000,0,"NONE","not compressed"))
    a=array("h",(round(9000*math.sin(math.tau*3100*i/48000)) for i in range(48000*6)))
    if sys.byteorder!="little": a.byteswap()
    wav.writeframes(a.tobytes())
logpath=result/"native.log"

def wait(fn,label,seconds=15):
    until=time.monotonic()+seconds
    while time.monotonic()<until:
        if value:=fn(): return value
        if proc.poll() is not None: break
        time.sleep(.08)
    raise AssertionError(f"{label}: {logpath.read_text()}")

def get_window(name):
    for _ in range(8):
        snap=subprocess.run(["xwininfo","-root","-tree"],text=True,capture_output=True)
        if not snap.returncode:
            tree=snap.stdout
            break
        time.sleep(.045)
    else:
        raise AssertionError("could not observe X11 window tree")
    for m in re.finditer(r'^\s*(0x[0-9a-f]+) "'+re.escape(name)+r'":',tree,re.M):
        info=subprocess.run(["xwininfo","-id",m[1]],text=True,capture_output=True)
        if not info.returncode and "Map State: IsViewable" in info.stdout:
            return m[1]
    return None

def geometry(wid):
    s=subprocess.check_output(["xwininfo","-id",wid],text=True)
    return tuple(int(re.search(r'^\s*'+k+r':\s*(-?\d+)',s,re.M)[1])
                 for k in ("Absolute upper-left X","Absolute upper-left Y","Width","Height"))

class Input:
    def __init__(self):
        self.x,self.t=c.CDLL("libX11.so.6"),c.CDLL("libXtst.so.6")
        self.x.XOpenDisplay.argtypes,self.x.XOpenDisplay.restype=[c.c_char_p],c.c_void_p
        self.x.XSetInputFocus.argtypes=[c.c_void_p,c.c_ulong,c.c_int,c.c_ulong]
        self.x.XRaiseWindow.argtypes=[c.c_void_p,c.c_ulong]
        self.x.XSync.argtypes=[c.c_void_p,c.c_int]
        self.x.XCloseDisplay.argtypes=[c.c_void_p]
        self.x.XStringToKeysym.argtypes,self.x.XStringToKeysym.restype=[c.c_char_p],c.c_ulong
        self.x.XKeysymToKeycode.argtypes,self.x.XKeysymToKeycode.restype=[c.c_void_p,c.c_ulong],c.c_uint
        self.t.XTestFakeMotionEvent.argtypes=[c.c_void_p,c.c_int,c.c_int,c.c_int,c.c_ulong]
        self.t.XTestFakeButtonEvent.argtypes=[c.c_void_p,c.c_uint,c.c_int,c.c_ulong]
        self.t.XTestFakeKeyEvent.argtypes=[c.c_void_p,c.c_uint,c.c_int,c.c_ulong]
        self.d=self.x.XOpenDisplay(None)
        assert self.d
    def sync(self): self.x.XSync(self.d,0)
    def focus(self,wid):
        self.x.XRaiseWindow(self.d,int(wid,16))
        self.x.XSetInputFocus(self.d,int(wid,16),1,0)
        self.sync()
    def pointer(self,wid,x,y):
        ox,oy,_,_=geometry(wid)
        self.t.XTestFakeMotionEvent(self.d,-1,ox+x,oy+y,0)
        self.sync()
    def click(self,wid,x,y):
        self.focus(wid)
        self.pointer(wid,x,y)
        time.sleep(.09)
        self.t.XTestFakeButtonEvent(self.d,1,1,0)
        self.sync()
        time.sleep(.08)
        self.t.XTestFakeButtonEvent(self.d,1,0,0)
        self.sync()
    def drag(self,wid,start,end,y):
        self.focus(wid)
        self.pointer(wid,start,y)
        time.sleep(.10)
        self.t.XTestFakeButtonEvent(self.d,1,1,0)
        self.sync()
        for i in range(1,9):
            self.pointer(wid,start+(end-start)*i//8,y)
            time.sleep(.03)
        self.t.XTestFakeButtonEvent(self.d,1,0,0)
        self.sync()
    def key(self,sym,down=None):
        code=self.x.XKeysymToKeycode(self.d,self.x.XStringToKeysym(sym.encode("ascii")))
        assert code,sym
        for press in (1,0) if down is None else (down,):
            self.t.XTestFakeKeyEvent(self.d,code,press,0)
        self.sync()
    def combo(self,key):
        self.key("Control_L",1); self.key(key); self.key("Control_L",0)
    def text(self,s):
        for ch in s:
            upper=ch.isupper() or ch=="_"
            if upper: self.key("Shift_L",1)
            self.key({"/":"slash",".":"period","-":"minus","_":"minus"," ":"space"}.get(ch,ch.lower()))
            if upper: self.key("Shift_L",0)
            time.sleep(.008)
    def close(self): self.x.XCloseDisplay(self.d)

def shot(wid,name):
    time.sleep(.14)
    subprocess.check_call(["import","-window",wid,str(result/(name+".png"))])

def mark(prefix,count=1):
    return wait(lambda:logpath.read_text().count(prefix)>=count,prefix)

def act(wid,xpos,ypos,ready,label):
    for _ in range(4):
        if value:=ready(): return value
        x.click(wid,xpos,ypos)
        try: return wait(ready,label,1.8)
        except AssertionError: pass
    return wait(ready,label)


def clips():
    return [line[5:] for line in logpath.read_text().splitlines() if line.startswith("CLIP ")]

def ready(epoch, expected):
    lines=[line for line in logpath.read_text().splitlines() if line.startswith("STATE ")]
    return bool(lines and f"epoch={epoch} ready={expected}" in lines[-1])

with logpath.open("w") as log:
    proc=subprocess.Popen([app,source],stdout=log,stderr=log)
    x=Input()
    try:
        w=wait(lambda:get_window("VoxGleam trial feature fixture"),"native fixture")
        mark("CLIP clipboard-sentinel")
        x.click(w,554,82)
        assert clips()==["clipboard-sentinel"],"copied before reviewed data"
        act(w,463,82,lambda:ready(1,"yes"),"measure first 5s")
        time.sleep(.35)
        assert clips()==["clipboard-sentinel"],"measuring overwrote clipboard"
        shot(w,"01-reviewed")
        act(w,554,82,lambda:len(clips())==2,"explicit copy")
        doc=json.loads(clips()[-1])
        f=doc["features"]
        assert f["durationSec"]==5 and f["sampleRateHz"]==48000
        assert f["bandRelativeDb"][4]==[2000,4000,0]
        assert set(f)=={"durationSec","sampleRateHz","rmsDbfs","samplePeakDbfs","activityWindowMs","activeThresholdDbfs","activePct","integratedLufs","truePeakDbtp","bandRelativeDb"}
        assert str(source) not in clips()[-1] and source.name not in clips()[-1]
        (result/"approved-prompt.json").write_text(clips()[-1]+"\n")
        shot(w,"02-copied")
        act(w,231,43,lambda:ready(2,"no"),"invalidate selection")
        act(w,345,43,lambda:clips()[-1]=="clipboard-sentinel","reset clipboard sentinel")
        x.click(w,554,82)
        assert clips()[-1]=="clipboard-sentinel"
        act(w,463,82,lambda:ready(2,"yes"),"measure new selection")
        raw=bytearray(source.read_bytes())
        raw[-100]^=1
        source.write_bytes(raw)
        at=source.stat()
        os.utime(source,ns=(at.st_atime_ns,at.st_mtime_ns+5_000_000_000))
        act(w,554,82,lambda:ready(2,"no"),"changed WAV declined")
        assert clips()[-1]=="clipboard-sentinel" and len([s for s in clips() if s.startswith("{")])==1
        shot(w,"03-stale")
        print("PASS native trial: inspect numeric feature card; only explicit copy; changed selection or source cannot change clipboard")
    except Exception:
        subprocess.call(["import","-window","root",str(result/"diagnostic.png")])
        raise
    finally:
        x.close()
        proc.terminate()
        try: proc.wait(5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
