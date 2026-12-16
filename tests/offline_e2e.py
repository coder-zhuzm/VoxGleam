"""Synthetic fixtures only. Never reads a microphone, connects, or uploads data."""
import argparse
from array import array
import hashlib
import json
import math
import pathlib
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import wave

def wav(path, audio, sr):
    samples = array("h", (max(-32768, min(32767, round(s * 32768))) for s in audio))
    if sys.byteorder != "little":
        samples.byteswap()
    with wave.open(str(path),"wb") as f:
        f.setparams((1, 2, sr, 0, "NONE", "not compressed"))
        f.writeframes(samples.tobytes())

def phrase(sr):
    """Not a human voice. Vary overtones, breath-like noise, loudness and F0."""
    rng = random.Random(123)
    phase=0.
    for n in range(12*sr):
        t=n/sr
        k=int(t*2)
        u=(t*2)%1.
        pitch=(140.,176.,220.,198.,165.,118.)[k%6]*(1+.008*math.sin(2*math.pi*5*t))
        phase+=2*math.pi*pitch/sr
        level=(.052,.09,.17,.36)[k%4]
        edge=min(1.,min(u,1.-u)*40.)
        if .75<u<.93 and k%3==0:
            yield .18*rng.uniform(-1.,1.)*math.sin(math.pi*(u-.75)/.18)
        else:
            yield level*edge*(math.sin(phase)+.27*math.sin(2.*phase)+.13*math.sin(4.*phase)+.07*math.sin(15.*phase))

def digest(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()

def read(p):
    return json.loads(p.read_text(encoding="utf-8"))

def check_levels(out, expected_samples, require_ffmpeg):
    doc=read(out/"levels.json")
    tracks=doc["tracks"]
    assert 2<=len(tracks)<=4
    assert doc["sampleCount"]==expected_samples
    assert max(t["truePeakDbtp"] for t in tracks)<=-1
    lus=[t["integratedLufs"] for t in tracks]
    assert max(lus)-min(lus)<=.5
    reveal=read(out/"reveal.json")
    assert doc["sessionId"]==reveal["sessionId"]==read(out/"presets.json")["sessionId"]
    assert doc["sessionId"]!=read(out/"analysis.json")["sessionId"]
    assert {t["label"] for t in reveal["tracks"]}=={t["label"] for t in tracks}
    assert sum(t["id"]=="dry" for t in reveal["tracks"])==1
    assert all(t["gainDb"]<=1e-7 for t in reveal["tracks"])
    dry_id=next(t for t in reveal["tracks"] if t["id"]=="dry")
    candidates=read(out/"presets.json")["candidates"]
    assert 1<=len(candidates)<=3
    assert len(candidates)==len(tracks)-1
    for c in candidates:
        assert c["params"]==read(out/("preset-"+c["id"]+".json"))["params"]
        assert -6<=c["params"]["outputDb"]<=6
        # Untrimmed candidate + total listening gain = audition level.
        # Applying the reusable preset without the temporary listening gain
        # restores the dry level, except for a stated peak/trim constraint.
        candidate=next(t for t in reveal["tracks"] if t["id"]==c["id"])
        offset=candidate["gainDb"]-dry_id["gainDb"]
        if "limited_output_trim" not in c["evidence"]:
            assert abs(c["params"]["outputDb"]-offset)<1e-6
        else: assert c["params"]["outputDb"]<=offset+1e-6
        assert len(c["params"]["eq"])==2
    dry_data=(out/(dry_id["label"]+".wav")).read_bytes()
    assert dry_data[48:52]==b"data" and len(dry_data)==56+4*expected_samples
    raw = array("f")
    raw.frombytes(dry_data[56:])
    if sys.byteorder!="little": raw.byteswap()
    with wave.open(str(out.parent/"take.wav"),"rb") as f:
        source=array("h"); source.frombytes(f.readframes(f.getnframes()))
    if sys.byteorder!="little": source.byteswap()
    g=10**(dry_id["gainDb"]/20)
    assert max(abs(v/32768.*g-y) for v,y in zip(source,raw))<1e-6
    if not require_ffmpeg: return
    assert shutil.which("ffmpeg"), "FFmpeg required for independent comparison"
    refs=[]
    for t in tracks:
        assert "id" not in t
        cp=subprocess.run(["ffmpeg","-nostdin","-hide_banner","-i",str(out/t["file"]),"-af","ebur128=peak=true","-f","null","-"],text=True,capture_output=True,check=True)
        s=cp.stderr.split("Summary:")[-1]
        measured=float(re.search(r"I:\s*([-\d.]+) LUFS",s)[1])
        peak=float(re.search(r"Peak:\s*([-\d.]+) dBFS",s)[1])
        assert abs(measured-t["integratedLufs"])<.2, (measured,t)
        assert peak<=-1.,(peak,t)
        refs.append(measured)
    assert max(refs)-min(refs)<=.5

def test(exe,work,rate,ffmpeg):
    work.mkdir()
    take=work/"take.wav"
    wav(take,phrase(rate),rate)
    before=digest(take)
    def call(*args,expected=0):
        cp=subprocess.run([str(exe),*map(str,args)],capture_output=True,text=True)
        assert cp.returncode==expected,(cp.returncode,cp.stderr,args)
    room=work/"room.wav"
    rng=random.Random(20)
    noise=lambda seconds, rms: (rng.uniform(-math.sqrt(3.),math.sqrt(3.))*10**(rms/20.) for _ in range(seconds*rate))
    wav(room,noise(2,-65),rate)
    out=work/"run"
    call("analyze","--input",take,"--room",room,"--out",out)
    report=read(out/"analysis.json")
    assert report["activeSec"]>=8 and report["voicedSec"]>=2
    assert abs(report["noiseFloorDbfs"]+65)<1
    assert report["sibilantEvents"]>=2, report
    render=("render","--input",take,"--report",out/"analysis.json","--goal","clarity","--out",out,"--seed",42)
    call(*render)
    check_levels(out,rate*12,ffmpeg)
    replay=work/"replay"
    call("audition","--input",take,"--room",room,"--out",replay,"--seed",42,"--goal","clarity")
    assert {f.name:digest(f) for f in out.iterdir()}=={f.name:digest(f) for f in replay.iterdir()}
    call(*render,expected=2)
    # Same WAV does not imply the same blind trial. A mismatched reveal must
    # remain detectable even when the shuffled order accidentally coincides.
    trial_ids={read(out/"levels.json")["sessionId"]}
    for label,seed,goal,use_room in [("newseed",43,"clarity",True),
                                    ("goal",42,"natural",True),
                                    ("noroom",42,"clarity",False)]:
        trial=work/label
        opt=["--room",room] if use_room else []
        call("audition","--input",take,"--out",trial,"--seed",seed,"--goal",goal,*opt)
        trial_id=read(trial/"levels.json")["sessionId"]
        assert trial_id not in trial_ids and trial_id==read(trial/"reveal.json")["sessionId"]
        trial_ids.add(trial_id)
    call("audition","--input",take,"--out",work/"seed","--seed","4294967296",expected=2)
    assert not (work/"seed").exists()
    assert before==digest(take)
    drift=work/"drift.wav"
    raw=bytearray(take.read_bytes()); raw[-10]^=1; drift.write_bytes(raw)
    call("render","--input",drift,"--report",out/"analysis.json","--out",work/"invalid",expected=2)
    assert not (work/"invalid").exists()
    for f0 in (140,220):
        for padding in (0,1):
            name=f"tone{f0}_{padding}"; src=work/(name+".wav")
            def tone():
                for n,v in enumerate(noise(5+padding,-65)):
                    y=math.sqrt(2)*10**(-24/20)*math.sin(2*math.pi*n*f0/rate) if n>=padding*rate else 0.
                    yield y+v
            wav(src,tone(),rate)
            call("audition","--input",src,"--out",work/name,expected=3)
            rep=read(work/name/"analysis.json")
            assert rep["noiseFloorDbfs"] is None
            assert rep["voicedSec"]>=4.9 and abs(rep["medianF0Hz"]-f0)<2 and "SUSTAINED_TONE" in rep["warnings"],rep
    for name, signal in [("noise",noise(10,-23)),("silence",[0.]*(rate*10)),("clip",(v*12 for v in phrase(rate)))]:
        src=work/(name+".wav");wav(src,signal,rate)
        call("audition","--input",src,"--out",work/name,expected=3)
        assert not (work/name/"levels.json").exists()
        rep=read(work/name/"analysis.json")
        assert rep["quality"]=="needs_retake"
        if name=="clip": assert "SUSPECT_CLIPPING" in rep["warnings"]
    # 8.000 s of changing F0 + 35 Hz rumble. Natural and warm produce
    # identical HPF-only signals and must share exactly one audition slot.
    short=work/"dedup";short.mkdir()
    def harmonic(n):
        t=n/rate
        p=2*math.pi*t*(180 if int(t)%2 else 220)
        return .35*(math.sin(p)+.4*math.sin(2*math.pi*35*t)+.18*math.sin(10*p))
    wav(short/"take.wav",(harmonic(n) for n in range(rate*8)),rate)
    call("audition","--input",short/"take.wav","--out",short/"run","--seed",5)
    candidates=read(short/"run"/"presets.json")["candidates"]
    assert {c["id"] for c in candidates}=={"natural","clear"},candidates
    assert all(c["params"]["hpfHz"]==60 for c in candidates)
    check_levels(short/"run",rate*8,ffmpeg)
    # A single near-full-scale onset is not repeated hard clipping. This
    # puts the TP protection path under load, rather than just checking headroom.
    transient=work/"transient";transient.mkdir()
    wav(transient/"take.wav",(.999 if n==5 else v for n,v in enumerate(phrase(rate))),rate)
    call("audition","--input",transient/"take.wav","--out",transient/"run","--seed",17)
    assert "NEAR_FULL_SCALE" in read(transient/"run"/"analysis.json")["warnings"]
    assert any("limited_output_trim" in c["evidence"] for c in read(transient/"run"/"presets.json")["candidates"])
    assert max(t["truePeakDbtp"] for t in read(transient/"run"/"levels.json")["tracks"])>=-1.4
    check_levels(transient/"run",rate*12,ffmpeg)
    print(f"PASS {rate} Hz: input checks, 4 tone fixtures, 3 refusals, deterministic A/B, seed/goal/room separation, dedup, transient TP, drift and overwrite protection, independent meter={ffmpeg}")
if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("exe",type=pathlib.Path)
    parser.add_argument("--ffmpeg",action="store_true")
    parser.add_argument("--keep",type=pathlib.Path)
    args=parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        root=args.keep or pathlib.Path(tmp)
        for rate in (48000,44100): test(args.exe.resolve(),root/str(rate),rate,args.ffmpeg)
