import {test} from 'node:test';
import assert from 'node:assert/strict';
import {scanPointPages} from '../features/data/page-index.mjs';
const signal = new AbortController().signal, fingerprint='a'.repeat(64);
const points=n=>Array.from({length:n},(_,i)=>({pointId:`p${String(i+1).padStart(4,'0')}`}));
function fixture(n){const rows=points(n),calls=[];return {calls,client:{pointIndex:async fields=>{calls.push(fields);let from=fields.afterPointId?rows.findIndex(p=>p.pointId===fields.afterPointId)+1:0;let page=rows.slice(from,from+fields.limit);return {activeRevisionId:'r1',indexFingerprint:fingerprint,points:page,nextAfterPointId:from+page.length<rows.length?page.at(-1).pointId:null};}}};}
test('400 点一批，保留每 100 点的页边界及授权筛选',async()=>{
  const f=fixture(807), updates=[];
  const result=await scanPointPages({client:f.client,fields:{projectId:'p',channelKey:'c',pointKind:'signal',order:'source'},revision:'r1',fingerprint,signal,onProgress:v=>updates.push(v)});
  assert.deepEqual(result.cursors,['','p0100','p0200','p0300','p0400','p0500','p0600','p0700','p0800']);assert.equal(result.count,807);assert.equal(result.complete,true);
  assert.deepEqual(f.calls.map(c=>c.afterPointId||''),['','p0400','p0800']);
  assert.ok(f.calls.every(c=>c.limit===400&&c.expectedActiveRevisionId==='r1'&&c.channelKey==='c'&&c.pointKind==='signal'));
  assert.equal(updates[0].complete,false);
});
test('恰好整百点不会多出空白末页',async()=>{
 for(const n of [0,100,400,401,800]){const f=fixture(n);const result=await scanPointPages({client:f.client,fields:{},revision:'r1',fingerprint,signal,onProgress:()=>{}});assert.equal(result.cursors.length,Math.max(1,Math.ceil(n/100)));assert.equal(result.count,n);}
});
test('拒绝错误版本、不完整批次及循环游标',async()=>{
  for (const body of [{activeRevisionId:'old',points:[],nextAfterPointId:null},{activeRevisionId:'r1',indexFingerprint:fingerprint,points:[{}],nextAfterPointId:'x'}])
    await assert.rejects(scanPointPages({client:{pointIndex:async()=>body},fields:{},revision:'r1',fingerprint,signal,onProgress:()=>{}}),/分页已变化/);
  await assert.rejects(scanPointPages({client:{pointIndex:async()=>({activeRevisionId:'r1',indexFingerprint:fingerprint,points:points(400),nextAfterPointId:'p0400'})},fields:{},revision:'r1',fingerprint,signal,onProgress:()=>{}}),/分页已变化/);
});
test('取消读取不发布结果',async()=>{
  const controller=new AbortController();controller.abort();
  await assert.rejects(scanPointPages({client:fixture(0).client,fields:{},revision:'r1',fingerprint,signal:controller.signal,onProgress:()=>{throw Error('unexpected');}}),{name:'AbortError'});
});
