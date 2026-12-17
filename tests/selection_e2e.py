"""Read-only long WAV, sparse synthetic fixtures, no equipment or user audio."""
import hashlib
import json
import pathlib
import struct
import subprocess
import sys
import tempfile
from array import array
from itertools import cycle, islice
from offline_e2e import phrase

def content(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def encoded(audio):
    samples=array("f",audio)
    if sys.byteorder!="little":
        samples.byteswap()
    return samples.tobytes()

def wav(path, rate, total, start, data, poison=False, channels=1):
    """Sparse 32-bit float RIFF, with metadata after data to test chunk walking."""
    trailing=b"JUNK\x04\x00\x00\x00test"
    stride=4*channels
    with path.open("wb") as f:
        f.write(struct.pack("<4sI4s4sIHHIIHH4sI",b"RIFF",36+stride*total+len(trailing),b"WAVE",
                            b"fmt ",16,3,channels,rate,rate*stride,stride,32,b"data",stride*total))
        f.seek(44+stride*start)
        f.write(data)
        if poison:
            f.seek(44+4*(start-1)); f.write(struct.pack("<f", float("nan")))
            f.seek(44+4*start+len(data)); f.write(struct.pack("<f",float("nan")))
        f.seek(44+stride*total); f.write(trailing)

def run(exe,probe,root,rate):
    work=root/str(rate); work.mkdir()
    length=rate*180
    start=rate*59+341
    count=rate*20
    data=encoded(islice(cycle(phrase(rate)),count))
    p=work/"song.wav"
    wav(p,rate,length,start,data,poison=True)
    before=content(p)
    mtime=p.stat().st_mtime_ns
    excerpt=work/"isolated.wav"
    wav(excerpt,rate,count,0,data)
    def call(*args,expected=0):
        cp=subprocess.run([str(exe),*map(str,args)],capture_output=True,text=True,timeout=30)
        assert cp.returncode==expected,(cp.returncode,cp.stderr,args)
    sel=("--start-frame",start,"--frame-count",count)
    out=work/"selected"
    call("audition","--input",p,"--out",out,"--goal","clarity","--seed",42,*sel)
    two=work/"two-step"
    call("analyze","--input",p,"--out",two,*sel)
    call("render","--input",p,"--report",two/"analysis.json","--out",two,"--goal","clarity","--seed",42,*sel)
    assert {f.name:content(f) for f in out.iterdir()}=={f.name:content(f) for f in two.iterdir()}
    isolated=work/"isolated"
    call("audition","--input",excerpt,"--out",isolated,"--goal","clarity","--seed",42)
    assert all(content(f)==content(isolated/f.name) for f in out.glob("*.wav"))
    assert len(list(out.glob("*.wav")))>=2
    report=json.loads((out/"analysis.json").read_text())
    assert report["selection"]["startFrame"]==start
    assert report["selection"]["frameCount"]==count
    assert report["selection"]["sourceFrames"]==length
    assert report["sampleCount"]==count
    # A clean, 180s + one-frame source: reject overlength independently of
    # the NaNs in song.wav. Accept the exact upper limit starting on frame 1.
    boundary=work/"limit.wav"
    wav(boundary,rate,length+1,1,data)
    bound_hash=content(boundary)
    exact=work/"exact"
    call("analyze","--input",boundary,"--out",exact,"--start-frame",1,"--frame-count",length)
    exact_doc=json.loads((exact/"analysis.json").read_text())
    assert exact_doc["selection"]["startFrame"]==1 and exact_doc["sampleCount"]==length
    for n,flags in enumerate([(),("--start-frame",0,"--frame-count",length+1)]):
        bad=work/f"too-long-{n}"
        call("analyze","--input",boundary,"--out",bad,*flags,expected=2)
        assert not bad.exists()
    assert content(boundary)==bound_hash
    # Raising the dry selection cap must not expand the separate room sample.
    room=work/"long-room.wav"
    wav(room,rate,rate*30+1,0,data)
    bad=work/"room-rejected"
    call("analyze","--input",excerpt,"--room",room,"--out",bad,expected=2)
    assert not bad.exists()
    for n,flags in enumerate([(),("--start-frame",start),
                               ("--start-frame",length,"--frame-count",1),
                               ("--start-frame",start,"--frame-count",0),
                               ("--start-frame",2**64-1,"--frame-count",count),
                               ("--start-frame",start-1,"--frame-count",count)]):
        bad=work/f"invalid-{n}"
        call("audition","--input",p,"--out",bad,*flags,expected=2)
        assert not bad.exists()
    for name,flags in [("offset",("--start-frame",start+1,"--frame-count",count-1)),
                       ("length",("--start-frame",start,"--frame-count",count-1))]:
        bad=work/name
        call("render","--input",p,"--report",out/"analysis.json","--out",bad,*flags,expected=2)
        assert not bad.exists()
    call("audition","--input",p,"--out",out,*sel,expected=2)
    # Stereo needs an explicit channel. Left has the known phrase while right
    # is silent; this rules out a silent downmix / always-read-left path.
    stereo=work/"stereo.wav"
    left=array("f")
    left.frombytes(data)
    if sys.byteorder!="little": left.byteswap()
    wav(stereo,rate,length,start,encoded(v for x in left for v in (x,0.)),channels=2)
    stereo_before=content(stereo)
    call("audition","--input",stereo,"--out",work/"missing-channel",*sel,expected=2)
    call("audition","--input",stereo,"--out",work/"bad-channel",*sel,"--channel",2,expected=2)
    left=work/"left"
    call("audition","--input",stereo,"--out",left,*sel,"--channel",0,"--goal","clarity","--seed",42)
    for f in left.glob("*.wav"): assert content(f)==content(isolated/f.name)
    l_doc=json.loads((left/"analysis.json").read_text())
    assert l_doc["selection"]["channel"]==0 and l_doc["selection"]["sourceChannels"]==2
    right=work/"right"
    call("audition","--input",stereo,"--out",right,*sel,"--channel",1,expected=3)
    assert json.loads((right/"analysis.json").read_text())["samplePeakLinear"]==0
    call("render","--input",stereo,"--report",left/"analysis.json","--out",work/"swapped",*sel,"--channel",1,expected=2)
    assert content(stereo)==stereo_before
    cp=subprocess.run([str(probe),str(p),str(start),str(count),str(work/"api")], text=True,
                      timeout=30,capture_output=True)
    assert cp.returncode==0,cp.stderr or cp.stdout
    assert not list(work.glob(".voxgleam-pending*"))
    assert content(p)==before, "source content changed"
    assert p.stat().st_mtime_ns==mtime, "source mtime changed"
    print(f"PASS {rate} Hz: 180s allowed, +1 frame refused, room still bounded at 30s; 180 s -> exactly 20 s, off-interval NaNs ignored, "
          "byte-matched WAVs, stereo channel checks, source SHA unchanged, stale/invalid/raced/cancelled rejected")

if __name__=="__main__":
    paths=[pathlib.Path(p).resolve() for p in sys.argv[1:]]
    assert len(paths)==2
    with tempfile.TemporaryDirectory(prefix="vox-range-") as tmp:
        for rate in (44100,48000):
            run(*paths,pathlib.Path(tmp),rate)
