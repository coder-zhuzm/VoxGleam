const test = require("node:test");
const assert = require("node:assert/strict");
const {validateLevels,validateReveal} = require("../../apps/audition/viewer.js");
const row=(label,integratedLufs=-23,truePeakDbtp=-3)=>({label,file:label+".wav",integratedLufs,truePeakDbtp});
const levels={schemaVersion:1,sessionId:"local-example",tracks:[row("A"),row("B",-23.2)]};
const key={schemaVersion:1,sessionId:"local-example",tracks:[{label:"A",id:"clear",gainDb:-1},{label:"B",id:"dry",gainDb:0}]};
test("accepts valid and variable candidate count",()=>{
  assert.equal(validateLevels(levels).length,2);
  assert.equal(validateLevels({...levels,tracks:[row("A")]}).length,1);
  assert.equal(validateReveal(levels,key).length,2);
});
test("rejects paths, duplicates, unmeasured and unfair comparison",()=>{
  for(const tracks of [[],[row("A"),row("A")],[{...row("A"),file:"../A.wav"}],
                       [row("A",null)],[row("A"),row("B",-23.6)],[row("A",-23,-0.7)]])
    assert.throws(()=>validateLevels({...levels,tracks}));
});
test("rejects mismatched or incomplete reveal files",()=>{
  assert.throws(()=>validateReveal(levels,{...key,sessionId:"other"}));
  assert.throws(()=>validateReveal(levels,{...key,tracks:key.tracks.map(x=>({...x,id:"clear"}))}));
});
