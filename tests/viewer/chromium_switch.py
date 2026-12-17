"""Opt-in local Chromium transport regression. No user audio or network."""
import argparse
from array import array
import json
import math
from pathlib import Path
import struct
import sys

from playwright.sync_api import expect, sync_playwright

RATE = 44100
SECONDS = 3
FRAMES = RATE * SECONDS
FREQUENCIES = [147, 223, 343, 479]
ROOT = Path(__file__).resolve().parents[2]
# Delay only delivery of real loadedmetadata callbacks. Chromium still opens
# the Blob and produces its native metadata/decode/state, not synthetic media.
HOLD = r"""
() => {
  const add=HTMLMediaElement.prototype.addEventListener;
  const remove=HTMLMediaElement.prototype.removeEventListener;
  const handlers=new WeakMap();
  window.pendingMetadata=[];
  window.holdMedia=false;
  HTMLMediaElement.prototype.addEventListener=function(type,fn,options) {
    if(type!=="loadedmetadata") return add.call(this,type,fn,options);
    const media=this;
    const wrapper=ev=>{
      const deliver=()=>fn.call(media,ev);
      if(window.holdMedia) window.pendingMetadata.push({url:media.currentSrc,deliver});
      else deliver();
    };
    handlers.set(fn,wrapper);
    add.call(media,type,wrapper,options);
  };
  HTMLMediaElement.prototype.removeEventListener=function(type,fn,options) {
    return remove.call(this,type,type==="loadedmetadata"?handlers.get(fn)||fn:fn,options);
  };
  const blob=URL.createObjectURL.bind(URL);
  window.knownUrls={};
  window.breakBlob=null;
  URL.createObjectURL=file=>{
    const url=blob(file.name===window.breakBlob?new Blob(["not a WAV"],{type:"audio/wav"}):file);
    window.knownUrls[file.name]=url;
    return url;
  };
}
"""


def fixture_files(damaged=None):
    payloads = []
    rows = []
    key_rows = []
    for i, hz in enumerate(FREQUENCIES):
        label = chr(ord("A") + i)
        samples = array("f", (.2 * math.cos(2 * math.pi * n * hz / RATE) for n in range(FRAMES)))
        if sys.byteorder != "little":
            samples.byteswap()
        pcm = samples.tobytes()
        header = struct.pack(
            "<4sI4s4sIHHIIHH4sII4sI", b"RIFF", 48 + len(pcm), b"WAVE", b"fmt ", 16,
            3, 1, RATE, RATE * 4, 4, 32, b"fact", 4, FRAMES, b"data", len(pcm))
        name = label + ".wav"
        payloads.append(dict(name=name, mimeType="audio/wav",
                             buffer=(header + pcm[:-4] if damaged == name else header + pcm)))
        rows.append(dict(label=label, file=name, integratedLufs=-23, truePeakDbtp=-4))
        key_rows.append(dict(label=label, id=["clear", "warm", "natural", "dry"][i], gainDb=0))
    for name, fields in [
        ("levels.json", dict(sampleRateHz=RATE, sampleCount=FRAMES, tracks=rows)),
        ("reveal.json", dict(tracks=key_rows)),
    ]:
        doc = dict(schemaVersion=1, sessionId="synthetic-four", **fields)
        payloads.append(dict(name=name, mimeType="application/json", buffer=json.dumps(doc).encode()))
    return payloads


def run(chromium):
    with sync_playwright() as p:
        browser = p.chromium.launch(headless=True, executable_path=chromium, args=[
            "--mute-audio", "--disable-background-networking", "--autoplay-policy=no-user-gesture-required"])
        page = browser.new_page()
        page.route("http*://**/*", lambda req: req.abort())
        errors = []
        page.on("pageerror", lambda e: errors.append(str(e)))
        page.add_init_script(f"({HOLD})()")
        page.goto((ROOT / "apps/audition/index.html").as_uri())
        picker = page.locator("#pick")
        buttons = page.locator("#tracks button")
        audio = page.locator("#audio")
        result = page.locator("#result li")
        reveal = page.locator("#reveal")
        expect(reveal).to_be_disabled()
        picker.set_input_files(fixture_files())
        expect(buttons).to_have_count(4)

        def current(label):
            page.wait_for_function(
                """l => { const a=document.querySelector("#audio");
                    return a.readyState>=1 && a.currentSrc===knownUrls[l+".wav"]; }""", arg=label)

        def hold_click(i):
            page.evaluate("() => {window.holdMedia=true; pendingMetadata.length=0;}")
            buttons.nth(i).click()
            page.wait_for_function(
                'i => pendingMetadata.some(ev=>ev.url===knownUrls[String.fromCharCode(65+i)+".wav"])', arg=i)

        def deliver(i, hold=False):
            page.evaluate("""({i,hold})=>{
                window.holdMedia=hold;
                const idx=pendingMetadata.findIndex(ev=>ev.url===knownUrls[String.fromCharCode(65+i)+".wav"]);
                if(idx===-1) throw Error("missing actual metadata");
                pendingMetadata.splice(idx,1)[0].deliver();
            }""", {"i": i, "hold": hold})

        current("A")
        assert audio.evaluate("a=>a.paused && a.currentTime===0")
        for i, hz in enumerate(FREQUENCIES):
            buttons.nth(i).click()
            current(chr(65 + i))
            assert audio.evaluate("a=>a.paused && a.duration===3")
            measured = audio.evaluate("""async a => {
                const ctx=new OfflineAudioContext(1,44100,44100);
                const pcm=(await ctx.decodeAudioData(await (await fetch(a.currentSrc)).arrayBuffer())).getChannelData(0);
                let n=0; for(let i=1;i<44100;++i) if(pcm[i-1]>0 && pcm[i]<=0) ++n;
                return n;
            }""")
            assert measured == hz, (i, measured)
        buttons.nth(0).click()
        current("A")
        audio.evaluate("async a=>{ a.muted=true; a.volume=.6; a.playbackRate=1.1; a.currentTime=.6; await a.play(); }")
        hold_click(1)
        # The old player remains controllable until the last request is ready.
        assert audio.evaluate('a=>a.currentSrc===knownUrls["A.wav"]&&!a.paused&&a.currentTime>=.6')
        expect(reveal).to_be_disabled()
        buttons.nth(2).click()
        page.wait_for_function('pendingMetadata.some(ev=>ev.url===knownUrls["C.wav"])')
        deliver(1, hold=True)  # superseded B event must do nothing
        current("A")
        deliver(2)
        current("C")
        page.wait_for_function("""() => {const a=document.querySelector("#audio");
            return !a.paused && a.currentTime>=.6 && a.currentTime<2.8 &&
                   a.muted && a.volume===.6 && a.playbackRate===1.1;}""")
        expect(buttons.nth(2)).to_have_attribute("aria-pressed", "true")

        hold_click(3)
        paused_at = audio.evaluate("a=>{a.pause();return a.currentTime}")
        deliver(3)
        current("D")
        assert audio.evaluate("(a,t)=>a.paused && Math.abs(a.currentTime-t)<.02", paused_at)
        hold_click(0)
        audio.evaluate("a=>{a.pause();a.currentTime=0;}")
        deliver(0)
        current("A")
        assert audio.evaluate("a=>a.paused&&a.currentTime===0")
        expect(result).to_have_count(0)
        reveal.click()
        expect(result).to_have_count(4)

        hold_click(1)
        old_urls=page.evaluate("Object.values(knownUrls)")
        picker.set_input_files(fixture_files(damaged="B.wav"))
        expect(page.locator("#status")).to_contain_text("B.wav")
        expect(page.locator("#session")).to_be_hidden()
        expect(buttons).to_have_count(0)
        deliver(1)  # cached callback after files replaced cannot resurrect playback
        assert not audio.get_attribute("src")
        assert page.evaluate("urls=>Promise.all(urls.map(u=>fetch(u).then(()=>false,()=>true)))",old_urls)==[True]*4

        page.evaluate('window.breakBlob="D.wav"')
        picker.set_input_files(fixture_files())
        current("A")
        buttons.nth(3).click()
        expect(page.locator("#status")).to_contain_text("无法播放试听 WAV：D.wav")
        expect(page.locator("#session")).to_be_hidden()
        assert audio.evaluate("a=>a.paused&&!a.src")
        expect(buttons).to_have_count(0)
        assert not errors, errors
        print("PASS real Chromium: all four media files distinct; rapid active switch, transport and offset; "
              "pause/stop preserved, stale metadata ignored, invalid headers and native media errors fail closed.")
        browser.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--chromium", help="Optional explicit local Chromium executable")
    run(parser.parse_args().chromium)
