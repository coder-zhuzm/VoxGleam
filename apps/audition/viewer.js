"use strict";
const fail = message => { throw new Error(message); };
const knownTracks = new Set(["dry", "natural", "clear", "warm"]);
const names = {dry:"原声",natural:"自然",clear:"清晰",warm:"温润"};
// Match the offline renderer's existing limits and canonical write_wav format.
const maxSelectionSeconds = 180;
const renderedHeaderBytes = 56;
const renderedSampleBytes = 4;
function validateLevels(doc) {
  if (doc?.schemaVersion === 1 && [44100,48000].includes(doc.sampleRateHz) &&
      Number.isSafeInteger(doc.sampleCount) && doc.sampleCount > doc.sampleRateHz * maxSelectionSeconds)
    fail("试听片段超过 " + maxSelectionSeconds + " 秒，请缩短选区或使用配套版本的试听页。");
  if (doc?.schemaVersion !== 1 || typeof doc.sessionId !== "string" || !doc.sessionId ||
      ![44100,48000].includes(doc.sampleRateHz) || !Number.isSafeInteger(doc.sampleCount) ||
      doc.sampleCount < 1 ||
      !Array.isArray(doc.tracks) || doc.tracks.length < 1 || doc.tracks.length > 4)
    fail("levels.json 的版本或试听列表不正确。");
  const seen = new Set();
  for (const row of doc.tracks) {
    if (!row || typeof row.label !== "string" || !/^[A-D]$/.test(row.label) || row.file !== row.label + ".wav" || seen.has(row.label) ||
        !Number.isFinite(row.integratedLufs) || !Number.isFinite(row.truePeakDbtp))
      fail("出现无效、重复或未测量的试听文件。");
    seen.add(row.label);
  }
  const loudness = doc.tracks.map(r=>r.integratedLufs);
  if (Math.max(...loudness)-Math.min(...loudness)>0.500001 ||
      doc.tracks.some(r=>r.truePeakDbtp>-0.999999)) fail("这轮没有通过等响或峰值验收。");
  return doc.tracks;
}
async function validateTrackWav(file, levels, name) {
  if (!file) fail("缺少试听 WAV：" + name);
  const dataBytes = levels.sampleCount * renderedSampleBytes;
  const total = renderedHeaderBytes + dataBytes;
  const mismatch = () => fail("试听 WAV 与本轮不符：" + name + "。请从同一输出目录重新选择。");
  if (file.size !== total) mismatch();
  const bytes = await file.slice(0, renderedHeaderBytes).arrayBuffer();
  if (bytes.byteLength !== renderedHeaderBytes) mismatch();
  const raw = new Uint8Array(bytes);
  const header = new DataView(bytes);
  const word = (at, text) => [...text].every((c,i) => raw[at+i] === c.charCodeAt(0));
  const u16 = at => header.getUint16(at,true);
  const u32 = at => header.getUint32(at,true);
  if (!word(0,"RIFF") || u32(4) !== total - 8 || !word(8,"WAVEfmt ") || u32(16) !== 16 ||
      u16(20) !== 3 || u16(22) !== 1 || u32(24) !== levels.sampleRateHz ||
      u32(28) !== levels.sampleRateHz * renderedSampleBytes || u16(32) !== renderedSampleBytes ||
      u16(34) !== 32 || !word(36,"fact") || u32(40) !== 4 || u32(44) !== levels.sampleCount ||
      !word(48,"data") || u32(52) !== dataBytes) mismatch();
}
function validateReveal(levels,key) {
  if (key?.schemaVersion !== 1 || levels.sessionId !== key.sessionId ||
      !Array.isArray(key.tracks) || key.tracks.length !== levels.tracks.length)
    fail("reveal.json 不属于这轮文件。");
  const ids = new Set(),labels = new Set(levels.tracks.map(r=>r.label));
  for (const row of key.tracks) {
    if (!row || !labels.delete(row.label) || !knownTracks.has(row.id) || ids.has(row.id) ||
        !Number.isFinite(row.gainDb)) fail("揭晓清单不完整。");
    ids.add(row.id);
  }
  if(!ids.has("dry")) fail("没有原声参照。");
  return key.tracks;
}
if (typeof module!=="undefined" && module.exports) module.exports = {validateLevels,validateTrackWav,validateReveal};
if (typeof document!=="undefined") {
  const byId = id=>document.getElementById(id);
  const pick=byId("pick"), status=byId("status"), pane=byId("session");
  let audio=byId("audio");
  const buttons=byId("tracks"), result=byId("result"), reveal=byId("reveal"), noPreference=byId("noPreference");
  let generation=0, switchId=0, urls=[], selected=null, levels, revealFile, revealed=false;
  let pending=null;
  const unload=media=>{
    media.pause();
    media.removeAttribute("src");
    media.load();
  };
  const detach=request=>{
    request.media.removeEventListener("loadedmetadata",request.ready);
    request.media.removeEventListener("error",request.failed);
    pending=null;
  };
  const cancelSwitch=()=>{
    if (!pending) return;
    const request=pending;
    detach(request);
    unload(request.media);
  };
  const reset=()=> {
    switchId++; selected=null; levels=null; revealFile=null; revealed=false; pane.hidden=true; buttons.replaceChildren(); result.replaceChildren();
    cancelSwitch();
    audio.removeEventListener("error",activeError);
    unload(audio);
    for(const url of urls) URL.revokeObjectURL(url);
    urls=[];
    reveal.disabled=true; noPreference.disabled=true;
  };
  function rejectLane(label) {
    ++generation;
    reset();
    status.textContent="无法播放试听 WAV："+label+"。请重新选择同一输出目录的文件。";
  }
  function activeError(event) {
    if (event.currentTarget===audio && selected!==null && audio.error) rejectLane(selected+".wav");
  }
  function showSelection(button, row) {
    selected=row.label;
    for(const item of buttons.children) item.setAttribute("aria-pressed",String(item===button));
    reveal.disabled=revealed||levels.tracks.length<2;
    noPreference.disabled=revealed||levels.tracks.length<2;
  }
  function switchLane(run,url,button,row) {
    if (run!==generation || pending?.url===url) return;
    const seq=++switchId;
    cancelSwitch();
    if (audio.currentSrc===url && audio.readyState>=1) return showSelection(button,row);
    reveal.disabled=true;
    noPreference.disabled=true;

    // Don't reset the audible player's src: loading another Blob can pause
    // it and reset its cursor before another click, losing transport intent.
    // Keep its native controls live while the *latest* candidate opens.
    const media=document.createElement("audio");
    media.preload="metadata";
    media.controls=true;
    const request={media,url,ready,failed};
    function failed() {
      if (run===generation && pending===request) rejectLane(row.file);
    }
    function ready() {
      if (run!==generation || pending!==request || media.currentSrc!==url || media.readyState<1) return;
      const expected=levels.sampleCount/levels.sampleRateHz;
      if (!Number.isFinite(media.duration) || Math.abs(media.duration-expected)>1/levels.sampleRateHz) return failed();
      const old=audio, time=old.currentTime, active=!old.paused && !old.ended;
      const focused=document.activeElement===old;
      try {
        if (Number.isFinite(time)) media.currentTime=Math.max(0,Math.min(time,media.duration));
        media.volume=old.volume;
        media.muted=old.muted;
        media.playbackRate=old.playbackRate;
      } catch { failed(); return; }
      detach(request);
      old.removeEventListener("error",activeError);
      unload(old); // Never play old and new lanes at the same time.
      media.id="audio";
      old.replaceWith(media);
      audio=media;
      if (focused) media.focus({preventScroll:true});
      media.addEventListener("error",activeError);
      showSelection(button,row);
      if (active) media.play().catch(error=>{
        if (run===generation && seq===switchId && audio===media && error?.name!=="AbortError")
          status.textContent="已切换。浏览器阻止了续播，请按播放。";
      });
    }
    pending=request;
    media.addEventListener("loadedmetadata",ready);
    media.addEventListener("error",failed);
    media.src=url;
  }
  window.addEventListener("pagehide",()=>{ generation++; reset(); status.textContent="等待文件。"; });
  async function localJson(file) {
    if (!file || file.size > 512*1024) fail("缺少清单，或清单文件过大。");
    return JSON.parse(await file.text());
  }
  pick.addEventListener("change",async()=>{
    const run=++generation; reset(); status.textContent="正在核对试听 WAV…";
    try {
      const files=new Map();
      for(const file of pick.files) {
        if(files.has(file.name)) fail("有重名文件。请选择同一个试听目录。");
        files.set(file.name,file);
      }
      if(!pick.files.length){status.textContent="等待文件。";return;}
      const next=await localJson(files.get("levels.json"));
      const tracks=validateLevels(next);
      if (run!==generation) return;
      const keyFile=files.get("reveal.json");
      if(!keyFile) fail("请选择同轮 reveal.json。");
      const trackFiles=tracks.map(row=>files.get(row.file));
      // Check every track before publishing any URL, button or session state.
      await Promise.all(tracks.map((row,i)=>validateTrackWav(trackFiles[i],next,row.file)));
      if (run!==generation) return;
      levels=next; revealFile=keyFile;
      for(const [i,row] of tracks.entries()) {
        const file=trackFiles[i];
        const url=URL.createObjectURL(file); urls.push(url);
        const button=document.createElement("button");
        button.type="button"; button.textContent=row.label; button.setAttribute("aria-pressed","false");
        button.addEventListener("click",()=>switchLane(run,url,button,row));
        buttons.append(button);
      }
      buttons.firstElementChild?.click(); pane.hidden=false;
      status.textContent=tracks.length===1?"这轮只有原声，没有可比较的候选。":`已载入 ${tracks.length} 版。先听，不看答案。`;
    } catch(error) {
      if(run!==generation) return;
      reset(); status.textContent=error.message;
    }
  });
  async function show(which) {
    if (!levels || pending || selected===null || revealed) return;
    const run=generation, seq=switchId;
    try {
      const key=await localJson(revealFile);
      if(run!==generation || seq!==switchId)return;
      const rows=validateReveal(levels,key);
      const label=document.createElement("p"); label.textContent=which?"你记录的偏好："+which:"你记录的偏好：无";
      const ul=document.createElement("ul");
      for(const row of [...rows].sort((a,b)=>a.label.localeCompare(b.label))) {
        const li=document.createElement("li");
        li.textContent=row.label+" · "+names[row.id]; ul.append(li);
      }
      if(revealed) return;
      revealed=true; result.replaceChildren(label,ul);
      reveal.disabled=true; noPreference.disabled=true;
    } catch(error) { if(run===generation && seq===switchId) status.textContent=error.message; }
  }
  reveal.addEventListener("click",()=>show(selected));
  noPreference.addEventListener("click",()=>show(null));
}
