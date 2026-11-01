import test from 'node:test';
import assert from 'node:assert/strict';
import {readContinuousDirectory, virtualWindow} from '../features/data/continuous.mjs';
const signal = new AbortController().signal;
test('continuous directory reads all batches with a frozen revision', async () => {
  const calls=[];
  const client={points:async fields=>{calls.push(fields);return {activeRevisionId:'r1',points:[{pointId:fields.afterPointId?'b':'a'}],nextAfterPointId:fields.afterPointId?null:'a'};}};
  const result=await readContinuousDirectory(client,{projectId:'p',q:'search'},signal);
  assert.deepEqual(result.points.map(p=>p.pointId),['a','b']);
  assert.equal(calls[1].expectedActiveRevisionId,'r1');assert.equal(calls[1].q,'search');assert.equal(calls[0].limit,100);
});
test('mixed revisions and duplicate points fail without partial results',async()=>{
  for(const changed of [true,false]) {
    let n=0;
    await assert.rejects(readContinuousDirectory({points:async()=>({activeRevisionId:++n===2&&changed?'r2':'r1',points:[{pointId:'a'}],nextAfterPointId:n===1?'a':null})},{},signal),/变化/);
  }
});
test('cancellation after a pending response drops the snapshot',async()=>{
  const controller=new AbortController();
  const result=await readContinuousDirectory({points:async()=>{controller.abort();return {points:[],nextAfterPointId:null};}},{},controller.signal);
  assert.equal(result,null);
});
test('virtual window stays bounded at beginning and end and after filtering',()=>{
  assert.deepEqual(virtualWindow(1252,0),{start:0,end:24});
  assert.deepEqual(virtualWindow(1252,1252*72),{start:1228,end:1252});
  assert.deepEqual(virtualWindow(2,90000),{start:0,end:2});
  for(let y=0;y<90000;y+=50) {const w=virtualWindow(1252,y);assert.ok(w.end-w.start<=24);}
});
test('directory budget refuses truncation and repeated cursors',async()=>{
  let n=0;
  await assert.rejects(readContinuousDirectory({points:async()=>({activeRevisionId:'r',points:Array.from({length:100},()=>({pointId:String(++n)})),nextAfterPointId:String(n)})},{},signal),/20000/);
  n=0;
  await assert.rejects(readContinuousDirectory({points:async()=>({activeRevisionId:'r',points:[{pointId:String(++n)}],nextAfterPointId:'stuck'})},{},signal),/游标/);
});
test('compact monitoring rows remain covered across scroll offsets',()=>{
  for(const rowHeight of [60,72]) for(const height of [240,620,1500]) for(let y=0;y<1252*rowHeight;y+=313) {
    const w=virtualWindow(1252,y,height,rowHeight);
    const first=Math.min(1251,Math.max(0,Math.floor((y-40)/rowHeight)));
    assert.ok(w.start<=first&&w.end>first);
    assert.ok(w.end-w.start<=31);
  }
  assert.deepEqual(virtualWindow(1252,1252*60,620,60),{start:1228,end:1252});
});
