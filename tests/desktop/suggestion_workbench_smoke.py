"""Native Workbench D7 smoke. Synthetic PCM only; no playback/driver activation.

Usage: suggestion_workbench_smoke.py SMOKE_APP SYNTHETIC_WAV NEW_RESULT_ROOT
Requires authenticated loopback Xvfb, XTest, xwininfo, import.
"""
import ctypes as c
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time
import wave

app, synth, result=(Path(x).resolve() for x in sys.argv[1:])
assert re.fullmatch(r"127\.0\.0\.1:[1-9][0-9]{0,3}",os.environ.get("DISPLAY",""))
assert Path(os.environ["XAUTHORITY"]).is_file()
result.mkdir()
source=result/"source.wav"
shutil.copyfile(synth,source)
with wave.open(str(source),"rb") as wav:
    assert wav.getnchannels()==1 and wav.getframerate() in (44100,48000)
    assert 8<=wav.getnframes()/wav.getframerate()<=30
    rate,frames=wav.getframerate(),wav.getnframes()
prior=result/"prior"
prior.mkdir()
local=result/"compare"
local.mkdir()
logpath=result/"native.log"

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def files(parent):
    return {str(p.relative_to(parent)):digest(p) for p in parent.rglob("*") if p.is_file()}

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

draft_caption="VoxGleam · 离线建议"
chooser_caption="选择本地对比保存位置"

def open_draft(main):
    return act(main,1020,574,lambda:get_window(draft_caption),"open draft")

def paste_and_apply(draft,inspect=False):
    x.click(draft,120,163)
    x.combo("v")
    x.click(draft,552,433)
    if inspect: shot(draft,"01-preview")
    x.click(draft,705,433)
    if inspect:
        time.sleep(.5)
        shot(draft,"02-applied")

def choose(draft,approve=True):
    d=act(draft,591,46,lambda:get_window(chooser_caption),"real local folder chooser")
    if not approve:
        _,_,w,h=geometry(d)
        act(d,w-145,h-22,lambda:not get_window(chooser_caption),"cancel folder")
        return
    _,_,w,h=geometry(d)
    x.click(d,w//2,h-60)
    x.combo("a"); x.text(str(local))
    act(d,w-48,h-22,lambda:not get_window(chooser_caption),"confirm folder")

with logpath.open("w") as log:
    proc=subprocess.Popen([app,"--draft-smoke",source,prior],stdout=log,stderr=log)
    x=Input()
    try:
        initial=digest(source)
        w=wait(lambda:get_window("VoxGleam"),"main window")
        mark("AUDITION_UI_READY")
        baseline=wait(lambda:next(prior.glob("VoxGleam-*/reveal.json"),None),"old blind session")
        prefs=json.loads(baseline.read_text())["tracks"]
        wanted=next(i for i,row in enumerate(prefs) if row["id"]!="dry")
        if wanted!=0:
            act(w,(775,821,868,914)[wanted],666,lambda:f"AUDITION_LANE {wanted}" in logpath.read_text(),"choose existing candidate")
        act(w,1068,666,lambda:f"AUDITION_VOTE {wanted}" in logpath.read_text(),"prior choice")
        act(w,1091,26,lambda:"AUDITION_EXPORT_CLICK" in logpath.read_text(),"baseline export")
        mark("AUDITION_EXPORTED")
        preserved=files(prior)
        assert len(preserved)>=8

        first=open_draft(w)
        mark("DRAFT_OPEN ")
        paste_and_apply(first,True)
        assert not list(local.iterdir()),"applying parameters produced files without authorization"
        choose(first,False)
        assert not list(local.iterdir()),"canceling the folder produced files"
        choose(first)
        mark("DRAFT_READY 0 audio=0")
        compare=wait(lambda:next(local.glob("*/levels.json"),None),"local A/B output")
        info=json.loads(compare.read_text())
        assert info["kind"]=="draft-comparison" and info["startFrame"]==0
        assert info["sampleCount"]==frames and info["sampleRateHz"]==rate
        assert {p.name for p in compare.parent.iterdir()}=={"A.wav","B.wav","levels.json"}
        assert {t["role"] for t in info["tracks"]}=={"original","draft"}
        assert max(t["truePeakDbtp"] for t in info["tracks"])<=-1
        assert abs(info["tracks"][0]["integratedLufs"]-info["tracks"][1]["integratedLufs"])<=.5
        assert files(prior)==preserved and digest(source)==initial
        shot(first,"03-ready")
        act(first,692,47,lambda:"DRAFT_LOCATION_COPIED" in logpath.read_text(),"copy directory only")

        # The smoke build delays only completed-result delivery to make the
        # actual native close/late-callback race deterministic (not production).
        choose(first)
        mark("DRAFT_STAGED",2)
        x.click(first,591,46)  # Duplicate click while the earlier render is pending.
        assert not get_window(chooser_caption)
        # Seed native mouse hover before act() so a large no-WM pointer
        # jump does not eat the first click; retry only unobserved closes.
        x.pointer(first,743,14)
        time.sleep(.22)
        act(first,743,14,lambda:not get_window(draft_caption),"close during delayed result")
        time.sleep(4.4)
        assert len(list(local.glob("*/levels.json")))==1
        assert all(not p.name.startswith(".voxgleam-pending-") for p in local.iterdir())

        # Click outside the modeless pane to initiate a real waveform selection.
        open_draft(w)
        x.drag(w,235,440,274)
        wait(lambda:not get_window(draft_caption),"drag revoked old draft")
        second=open_draft(w)
        mark("DRAFT_OPEN ",3)
        opened=re.findall(r"DRAFT_OPEN (\d+) (\d+) output=0",logpath.read_text())
        assert len(opened)>=2 and opened[-1]!=opened[0]
        paste_and_apply(second)
        # The altered WAV remains the same filename and size, but cannot be
        # silently adopted as the source of the already drawn range.
        raw=bytearray(source.read_bytes())
        raw[-100]^=1
        source.write_bytes(raw)
        stamp=source.stat()
        os.utime(source,ns=(stamp.st_atime_ns,stamp.st_mtime_ns+5_000_000_000))
        choose(second)
        mark("DRAFT_REFUSED 2 audio=0")
        assert len(list(local.glob("*/levels.json")))==1 and files(prior)==preserved
        assert all(not p.name.startswith(".voxgleam-pending-") for p in local.iterdir())
        shot(second,"04-stale-refused")
        act(second,743,14,lambda:not get_window(draft_caption),"manual draft close")
        print("PASS native Workbench: explicit paste/review/apply, real directory cancel and choose, local matched A/B, drag close, changed source denied, old blind/export bytes unchanged, late-close/duplicate safe, no playback")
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
