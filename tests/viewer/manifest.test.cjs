const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const vm = require("node:vm");
const {validateLevels,validateTrackWav,validateReveal} = require("../../apps/audition/viewer.js");

const row=(label,integratedLufs=-23,truePeakDbtp=-3)=>({label,file:label+".wav",integratedLufs,truePeakDbtp});
const levels={schemaVersion:1,sessionId:"local-example",sampleRateHz:48000,sampleCount:8,
              tracks:[row("A"),row("B",-23.2)]};
const key={schemaVersion:1,sessionId:"local-example",tracks:[{label:"A",id:"clear",gainDb:-1},{label:"B",id:"dry",gainDb:0}]};
test("accepts valid and variable candidate count",()=>{
  assert.equal(validateLevels(levels).length,2);
  assert.equal(validateLevels({...levels,tracks:[row("A")]}).length,1);
  assert.equal(validateLevels({...levels,sampleRateHz:44100,sampleCount:30*44100}).length,2);
  for (const rate of [44100,48000]) {
    for (const count of [30*rate,30*rate+1,60*rate,180*rate])
      assert.equal(validateLevels({...levels,sampleRateHz:rate,sampleCount:count}).length,2);
  }
  assert.equal(validateReveal(levels,key).length,2);
});
test("rejects missing/invalid format, paths, duplicates, and unfair comparison",()=>{
  for(const metadata of [{sampleRateHz:undefined},{sampleCount:undefined},{sampleRateHz:8000},
                         {sampleCount:0},{sampleCount:1.5},{sampleCount:180*48000+1},{sampleRateHz:44100,sampleCount:180*44100+1}])
    assert.throws(()=>validateLevels({...levels,...metadata}));
  for(const tracks of [[],[row("A"),row("A")],[{...row("A"),file:"../A.wav"}],
                       [{...row("A"),label:["A"]}],[row("A",null)],
                       [row("A"),row("B",-23.6)],[row("A",-23,-0.7)]])
    assert.throws(()=>validateLevels({...levels,tracks}));
});
test("rejects mismatched or incomplete reveal files",()=>{
  assert.throws(()=>validateReveal(levels,{...key,sessionId:"other"}));
  assert.throws(()=>validateReveal(levels,{...key,tracks:key.tracks.map(x=>({...x,id:"clear"}))}));
});

function fixture({name="A.wav",rate=48000,frames=8,mutate=()=>{},trim=0,wait,source="new"} = {}) {
  const data=Buffer.alloc(56+4*frames);
  data.write("RIFF",0); data.writeUInt32LE(data.length-8,4); data.write("WAVEfmt ",8);
  data.writeUInt32LE(16,16); data.writeUInt16LE(3,20); data.writeUInt16LE(1,22);
  data.writeUInt32LE(rate,24); data.writeUInt32LE(rate*4,28); data.writeUInt16LE(4,32); data.writeUInt16LE(32,34);
  data.write("fact",36); data.writeUInt32LE(4,40); data.writeUInt32LE(frames,44);
  data.write("data",48); data.writeUInt32LE(4*frames,52);
  mutate(data);
  return {name,source,size:data.length-trim,slice(start,end) {
    assert.deepEqual([start,end],[0,56],"reads only the compiler's 56-byte header");
    return {arrayBuffer:async()=>{
      if(wait) await wait.promise;
      return new Uint8Array(data.subarray(start,end)).buffer;
    }};
  }};
}
test("recognizes only the current single-channel, float32 CLI render format",async()=>{
  await validateTrackWav(fixture(),levels,"A.wav");
  await validateTrackWav(fixture({rate:44100}),{...levels,sampleRateHz:44100},"A.wav");
  for(const wav of [fixture({rate:44100}),fixture({frames:9}),fixture({trim:1}),
      fixture({mutate:b=>b.write("NOTW",0)}),fixture({mutate:b=>b.writeUInt16LE(1,20)}),
      fixture({mutate:b=>b.writeUInt16LE(2,22)}),fixture({mutate:b=>b.writeUInt32LE(9,44)}),
      fixture({mutate:b=>b.writeUInt32LE(36,52)})]){
    await assert.rejects(validateTrackWav(wav,levels,"A.wav"),/本轮不符/);
  }
});

function deferred() {
  let resume;
  const promise=new Promise(resolve=>{ resume=resolve; });
  return {promise,resume};
}
function harness() {
  // Run the production script's selection, playback-binding and reveal code;
  // the real file URL / Blob path is covered by the browser smoke script.
  class Control {
    constructor(){ this.handlers={}; this.children=[]; this.paused=true; this.currentTime=0; this.src=""; }
    addEventListener(event,fn){ assert.equal(this.handlers[event],undefined); this.handlers[event]=fn; }
    removeEventListener(event,fn){ if(this.handlers[event]===fn) delete this.handlers[event]; }
    replaceChildren(...children){ this.children=children; }
    append(child){ this.children.push(child); }
    get firstElementChild(){ return this.children[0]; }
    setAttribute(){}
    removeAttribute(key){ if(key==="src") this.src=""; }
    pause(){ this.paused=true; }
    load(){}
    click(){ return this.handlers.click(); }
  }
  const c=Object.fromEntries("pick status audio session tracks result reveal noPreference".split(" ").map(k=>[k,new Control()]));
  const active=new Set(), window=new Control();
  const context={document:{getElementById:id=>c[id],createElement:()=>new Control()},window,
    URL:{createObjectURL:f=>{ const url="blob:"+f.source+"/"+f.name; active.add(url); return url; },
         revokeObjectURL:url=>active.delete(url)}};
  vm.runInNewContext(fs.readFileSync(require.resolve("../../apps/audition/viewer.js"),"utf8"),context);
  const json=(name,data)=>({name,size:JSON.stringify(data).length,text:async()=>JSON.stringify(data)});
  const select=(...files)=>{
    c.pick.files=[json("levels.json",levels),json("reveal.json",key),...files];
    return c.pick.handlers.change();
  };
  return {c,active,select,window};
}
const pendingEventLoop=()=>new Promise(resolve=>setImmediate(resolve));

test("bad replacement revokes old URLs and exposes no partial set or reveal controls",async()=>{
  const {c,active,select}=harness();
  await select(fixture(),fixture({name:"B.wav"}));
  assert.equal(active.size,2);
  await select(fixture(),fixture({name:"B.wav",trim:1}));
  assert.equal(active.size,0);
  assert.equal(c.audio.src,"");
  assert.equal(c.tracks.children.length,0);
  assert.equal(c.session.hidden,true);
  assert.equal(c.reveal.disabled,true);
  assert.match(c.status.textContent,/B\.wav/);
});
test("a late or failing older read cannot set URLs or replace current status",async()=>{
  for(const mutate of [()=>{},b=>b.write("NOTW",0)]){
    const {c,active,select}=harness();
    const wait=deferred();
    const old=select(fixture({wait,mutate,source:"old"}),fixture({name:"B.wav",source:"old"}));
    await pendingEventLoop();
    assert.equal(active.size,0,"there is no partial set while one header is pending");
    assert.equal(c.session.hidden,true);
    assert.match(c.status.textContent,/正在核对/);
    await select(fixture(),fixture({name:"B.wav"}));
    const current=c.status.textContent;
    wait.resume();
    await old;
    assert.deepEqual([...active],["blob:new/A.wav","blob:new/B.wav"]);
    assert.equal(c.status.textContent,current);
    assert.equal(c.tracks.children.length,2);
  }
});
test("leaving during a pending read invalidates the entire selection",async()=>{
  const {c,active,select,window}=harness();
  const wait=deferred();
  const pending=select(fixture({wait}),fixture({name:"B.wav"}));
  await pendingEventLoop();
  window.handlers.pagehide();
  wait.resume();
  await pending;
  assert.equal(active.size,0);
  assert.equal(c.session.hidden,true);
  assert.equal(c.status.textContent,"等待文件。");
});
test("reveals only on explicit action after the validated selection",async()=>{
  const {c,select}=harness();
  await select(fixture(),fixture({name:"B.wav"}));
  assert.equal(c.result.children.length,0);
  await c.noPreference.click();
  assert.equal(c.result.children[0].textContent,"你记录的偏好：无");
  assert.equal(c.reveal.disabled,true);
});
test("switching owns just one metadata wait; a stale playback rejection is ignored",async()=>{
  const {c,select}=harness();
  await select(fixture(),fixture({name:"B.wav"}));
  const [a,b]=c.tracks.children;
  const oldMetadata=c.audio.handlers.loadedmetadata;
  b.click();
  const bMetadata=c.audio.handlers.loadedmetadata;
  assert.notEqual(bMetadata,oldMetadata);
  b.click();
  assert.equal(c.audio.handlers.loadedmetadata,bMetadata,"same track keeps its pending wait");
  bMetadata();
  assert.equal(c.audio.handlers.loadedmetadata,bMetadata,"an unrelated notification is ignored");
  let rejectPlay;
  c.audio.play=()=>new Promise((_,reject)=>{ rejectPlay=reject; });
  c.audio.paused=false;
  a.click();
  c.audio.currentSrc=c.audio.src;
  c.audio.readyState=1;
  c.audio.handlers.loadedmetadata();
  assert.equal(c.audio.handlers.loadedmetadata,undefined);
  const oldStatus=c.status.textContent;
  b.click();
  rejectPlay(new Error("older track play aborted"));
  await pendingEventLoop();
  assert.equal(c.status.textContent,oldStatus);
  await select(fixture(),fixture({name:"B.wav",trim:1}));
  assert.equal(c.audio.handlers.loadedmetadata,undefined);
});
