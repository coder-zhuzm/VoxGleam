"""Native JUCE file chooser and rack import under authenticated isolated Xvfb."""
import ctypes as c
import hashlib
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import time
import wave

app, analysis_fixture, out = (Path(a).resolve() for a in sys.argv[1:])
assert re.fullmatch(r"127\.0\.0\.1:[1-9][0-9]{0,3}", os.environ.get("DISPLAY", ""))
assert Path(os.environ["XAUTHORITY"]).is_file()
out.mkdir()

def wait(fn, label, seconds=11):
    until=time.monotonic()+seconds
    while time.monotonic()<until:
        result=fn()
        if result:
            return result
        if proc.poll() is not None:
            break
        time.sleep(.07)
    raise AssertionError(label+" did not complete: "+logpath.read_text())

def get_window(name):
    tree=subprocess.check_output(["xwininfo","-root","-tree"],text=True)
    m=re.search(r'^\s*(0x[0-9a-f]+) "'+re.escape(name)+r'":',tree,re.M)
    return m[1] if m else None

def geometry(wid):
    txt=subprocess.check_output(["xwininfo","-id",wid],text=True)
    return tuple(int(re.search(r'^\s*'+re.escape(k)+r':\s*(-?\d+)',txt,re.M)[1])
        for k in ("Absolute upper-left X","Absolute upper-left Y","Width","Height"))

class Input:
    def __init__(self):
        self.x,self.t=c.CDLL("libX11.so.6"),c.CDLL("libXtst.so.6")
        self.x.XOpenDisplay.argtypes=[c.c_char_p]
        self.x.XOpenDisplay.restype=c.c_void_p
        self.x.XSetInputFocus.argtypes=[c.c_void_p,c.c_ulong,c.c_int,c.c_ulong]
        self.x.XRaiseWindow.argtypes=[c.c_void_p,c.c_ulong]
        self.x.XSync.argtypes=[c.c_void_p,c.c_int]
        self.x.XCloseDisplay.argtypes=[c.c_void_p]
        self.x.XStringToKeysym.argtypes=[c.c_char_p]
        self.x.XStringToKeysym.restype=c.c_ulong
        self.x.XKeysymToKeycode.argtypes=[c.c_void_p,c.c_ulong]
        self.x.XKeysymToKeycode.restype=c.c_uint
        self.t.XTestFakeMotionEvent.argtypes=[c.c_void_p,c.c_int,c.c_int,c.c_int,c.c_ulong]
        self.t.XTestFakeButtonEvent.argtypes=[c.c_void_p,c.c_uint,c.c_int,c.c_ulong]
        self.t.XTestFakeKeyEvent.argtypes=[c.c_void_p,c.c_uint,c.c_int,c.c_ulong]
        self.d=self.x.XOpenDisplay(None)
        assert self.d
    def sync(self):
        self.x.XSync(self.d,0)
    def focus(self,wid):
        self.x.XRaiseWindow(self.d,int(wid,16))
        self.x.XSetInputFocus(self.d,int(wid,16),1,0)
        self.sync()
    def click(self,wid,x,y):
        ox,oy,_,_=geometry(wid)
        self.focus(wid)
        self.t.XTestFakeMotionEvent(self.d,-1,ox+x,oy+y,0)
        self.sync()
        time.sleep(.12)
        self.t.XTestFakeButtonEvent(self.d,1,1,0)
        self.sync()
        time.sleep(.10)
        self.t.XTestFakeButtonEvent(self.d,1,0,0)
        self.sync()
    def key(self,sym,down=None):
        code=self.x.XKeysymToKeycode(self.d,self.x.XStringToKeysym(sym.encode("ascii")))
        assert code, sym
        for press in (1,0) if down is None else (down,):
            self.t.XTestFakeKeyEvent(self.d,code,press,0)
        self.sync()
    def text(self,s):
        for ch in s:
            if ch=="_": self.key("Shift_L",1)
            self.key({"/":"slash",".":"period","-":"minus","_":"minus"}.get(ch,ch))
            if ch=="_": self.key("Shift_L",0)
            time.sleep(.009)
    def close(self):
        self.x.XCloseDisplay(self.d)

def shot(wid,name):
    time.sleep(.17)
    subprocess.check_call(["import","-window",wid,str(out/(name+".png"))])

def synthetic(path,rate):
    data=bytearray()
    for i in range(rate*2):
        t=i/rate
        a=math.sin(math.pi*2*220*t)*(0.58 if .18<t%1.<.83 else .03)
        b=math.sin(math.pi*2*316*t)*(0.36 if .28<t%1.<.75 else .02)
        data+=struct.pack("<hh",int(a*32767),int(b*32767))
    with wave.open(str(path),"wb") as f:
        f.setparams((2,2,rate,0,"NONE","none"))
        f.writeframes(data)

with tempfile.TemporaryDirectory(prefix="vox-backing-") as tmp:
    good=Path(tmp)/"stereo.wav"
    bad=Path(tmp)/"bad.wav"
    synthetic(good,44100)
    synthetic(bad,32000)
    initial=hashlib.sha256(good.read_bytes()).digest()
    logpath=out/"native.log"
    with logpath.open("w") as log:
        proc=subprocess.Popen([app,"--rack-smoke",analysis_fixture],stdout=log,stderr=log,
                              env={**os.environ,"VOX_BACKING_SMOKE":"1"})
        x=Input()
        try:
            w=wait(lambda:get_window("VoxGleam"),"main window")
            marker=lambda s: wait(lambda:s in logpath.read_text(),s)
            marker("RACK_SOURCE 1")
            def act(wid,xpos,ypos,ready,label):
                for _ in range(4):
                    value=ready()
                    if value:return value
                    x.click(wid,xpos,ypos)
                    try:return wait(ready,label,1.8)
                    except AssertionError:pass
                return wait(ready,label,2)
            shot(w,"analysis-before")
            act(w,615,28,lambda:"RACK_TAB rack output=0 state=0 armed=0" in logpath.read_text(),"rack tab")
            def dialog():
                d=act(w,690,138,lambda:get_window("选择伴奏 WAV"),"JUCE backing file chooser")
                x.focus(d)
                time.sleep(.25)
                return d
            def choose(path, name):
                d=dialog()
                _,_,width,height=geometry(d)
                shot(d,name)
                x.click(d,width//2,height-60)
                x.key("Control_L",1);x.key("a");x.key("Control_L",0)
                x.text(str(path))
                time.sleep(.30)
                act(d,width-55,height-22,lambda:not get_window("选择伴奏 WAV"),"chooser Open")
            choose(good,"chooser")
            marker("BACKING IMPORTED armed=0 channels=2 rate=44100 frames=88200")
            shot(w,"stereo")
            choose(bad,"invalid-chooser")
            marker("BACKING REJECTED armed=0 channels=2 rate=44100 frames=88200")
            shot(w,"rejected-keeps-stereo")
            d=dialog()
            _,_,width,height=geometry(d)
            act(d,width-145,height-22,lambda:not get_window("选择伴奏 WAV"),"chooser Cancel")
            marker("BACKING CHOOSER_CANCELLED armed=0 channels=2 rate=44100 frames=88200")
            match="RACK_TAB analysis output=0 state=0 armed=0 source=1 start=0 end=576000"
            act(w,533,28,lambda:match in logpath.read_text(),"return to Analysis")
            assert "armed=1" not in logpath.read_text() and "output=1" not in logpath.read_text()
            assert hashlib.sha256(good.read_bytes()).digest()==initial
        except Exception:
            (out/"windows.txt").write_text(subprocess.check_output(["xwininfo","-root","-tree"],text=True))
            subprocess.call(["import","-window","root",str(out/"diagnostic.png")])
            raise
        finally:
            x.close()
            proc.terminate()
            try:proc.wait(5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
print("PASS native JUCE file chooser: real stereo waveform, invalid/cancel retain last valid file, Analysis range intact, never armed")
