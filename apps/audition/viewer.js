"use strict";
const fail = message => { throw new Error(message); };
const knownTracks = new Set(["dry", "natural", "clear", "warm"]);
const names = {dry:"原声",natural:"自然",clear:"清晰",warm:"温润"};
function validateLevels(doc) {
  if (doc?.schemaVersion !== 1 || typeof doc.sessionId !== "string" || !doc.sessionId ||
      !Array.isArray(doc.tracks) || doc.tracks.length < 1 || doc.tracks.length > 4)
    fail("levels.json 的版本或试听列表不正确。");
  const seen = new Set();
  for (const row of doc.tracks) {
    if (!row || !/^[A-D]$/.test(row.label) || row.file !== row.label + ".wav" || seen.has(row.label) ||
        !Number.isFinite(row.integratedLufs) || !Number.isFinite(row.truePeakDbtp))
      fail("出现无效、重复或未测量的试听文件。");
    seen.add(row.label);
  }
  const loudness = doc.tracks.map(r=>r.integratedLufs);
  if (Math.max(...loudness)-Math.min(...loudness)>0.500001 ||
      doc.tracks.some(r=>r.truePeakDbtp>-0.999999)) fail("这轮没有通过等响或峰值验收。");
  return doc.tracks;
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
if (typeof module!=="undefined" && module.exports) module.exports = {validateLevels,validateReveal};
if (typeof document!=="undefined") {
  const byId = id=>document.getElementById(id);
  const pick=byId("pick"), status=byId("status"), audio=byId("audio"), pane=byId("session");
  const buttons=byId("tracks"), result=byId("result"), reveal=byId("reveal"), noPreference=byId("noPreference");
  let generation=0, switchId=0, urls=[], selected=null, levels, revealFile, revealed=false;
  const reset=()=> {
    switchId++; selected=null; revealFile=null; revealed=false; pane.hidden=true; buttons.replaceChildren(); result.replaceChildren();
    audio.pause(); audio.removeAttribute("src"); audio.load();
    for(const url of urls) URL.revokeObjectURL(url);
    urls=[];
    reveal.disabled=true; noPreference.disabled=true;
  };
  window.addEventListener("pagehide",reset);
  async function localJson(file) {
    if (!file || file.size > 512*1024) fail("缺少清单，或清单文件过大。");
    return JSON.parse(await file.text());
  }
  pick.addEventListener("change",async()=>{
    const run=++generation; reset();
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
      levels=next; revealFile=files.get("reveal.json");
      if(!revealFile) fail("请选择同轮 reveal.json。");
      for(const row of tracks) {
        const file=files.get(row.file);
        if(!file || file.size<44) fail("缺少试听 WAV："+row.file);
        const url=URL.createObjectURL(file); urls.push(url);
        const button=document.createElement("button");
        button.type="button"; button.textContent=row.label; button.setAttribute("aria-pressed","false");
        button.addEventListener("click",()=>{
          const time=audio.currentTime, active=!audio.paused, seq=++switchId;
          selected=row.label;
          for(const item of buttons.children) item.setAttribute("aria-pressed",String(item===button));
          if(audio.src!==url) {
            audio.src=url;
            audio.addEventListener("loadedmetadata",()=>{
              if(seq!==switchId) return;
              if(Number.isFinite(time)) audio.currentTime=Math.min(time,audio.duration||0);
              if(active) audio.play().catch(()=>{ status.textContent="已切换。如果没自动播放，请按播放。"; });
            },{once:true});
          }
          reveal.disabled=revealed||tracks.length<2; noPreference.disabled=revealed||tracks.length<2;
        });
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
    const run=generation;
    try {
      const key=await localJson(revealFile);
      if(run!==generation)return;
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
    } catch(error) { if(run===generation) status.textContent=error.message; }
  }
  reveal.addEventListener("click",()=>show(selected));
  noPreference.addEventListener("click",()=>show(null));
}
