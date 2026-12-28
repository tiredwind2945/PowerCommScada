import test from 'node:test';
import assert from 'node:assert/strict';
import {subscribeAuxiliaryPoints} from '../features/auxiliary/live.mjs';
function clock(){const jobs=new Map();let id=0;return {jobs,setTimeout(fn,ms){jobs.set(++id,{fn,ms});return id;},clearTimeout(id){jobs.delete(id);},flush(){for(const [id,{fn}] of [...jobs]){jobs.delete(id);fn();}}};}
function paintClock(){
  const frames=new Map();let now=0,id=0;
  return {...clock(),frames,performance:{now:()=>now},advance(ms){now+=ms;},
    requestAnimationFrame(fn){frames.set(++id,fn);return id;},
    cancelAnimationFrame(id){frames.delete(id);},
    paint(){for(const [id,fn] of [...frames]){frames.delete(id);fn();}}};
}
test('sparse trusted snapshots reach the next paint, bursts retain one latest update per 100ms',()=>{
  const timers=paintClock(),updates=[];let update;
  const stop=subscribeAuxiliaryPoints({points:[{}]},v=>updates.push(v),assert.fail,(_context,receive)=>{update=receive;return ()=>{};},timers);
  const send=value=>update({p:{confirmed:true,value}});
  send(1);send(2);
  assert.equal(timers.frames.size,1);assert.equal(timers.jobs.size,1);
  const obsoleteDeadline=[...timers.jobs.values()][0].fn;
  timers.advance(16);timers.paint();
  assert.deepEqual(updates.map(v=>v.p.value),[2]);assert.equal(timers.jobs.size,0);
  timers.advance(20);
  for(let value=3;value<=100;++value)send(value);
  obsoleteDeadline();
  assert.equal(updates.length,1);assert.equal(timers.frames.size,0);
  assert.deepEqual([...timers.jobs.values()].map(job=>job.ms),[80]);
  timers.advance(80);timers.flush();
  assert.deepEqual(updates.map(v=>v.p.value),[2,100]);
  timers.advance(500);send(101);
  const suspendedFrame=[...timers.frames.values()][0];
  assert.deepEqual([...timers.jobs.values()].map(job=>job.ms),[100]);
  timers.advance(100);timers.flush();suspendedFrame();
  assert.equal(timers.frames.size,0);assert.deepEqual(updates.map(v=>v.p.value),[2,100,101]);stop();
});
test('a missing reading, revoked scope or stop cancels both pending paint and deadline',()=>{
  const timers=paintClock(),updates=[];let update,deny;
  const subscribe=()=>subscribeAuxiliaryPoints({points:[{}]},v=>updates.push(v),()=>{},(_context,receive,error)=>{
    update=receive;deny=error;return ()=>{};
  },timers);
  const stop=subscribe();
  update({p:{confirmed:true,value:1}});
  const oldFrame=[...timers.frames.values()][0];
  update({p:{confirmed:true,state:null}});
  assert.equal(updates.length,1);assert.equal(updates[0].p.state,null);
  assert.equal(timers.frames.size,0);assert.equal(timers.jobs.size,0);
  for(let value=0;value<20;value++)update({p:{confirmed:true,state:null},other:{confirmed:true,value}});
  assert.equal(updates.length,1);assert.equal(timers.frames.size,1);
  update({p:{confirmed:true,value:2}});oldFrame();
  assert.equal(updates.length,1);assert.equal(timers.frames.size,1);
  deny({status:403});
  assert.deepEqual(updates.at(-1),{});assert.equal(timers.frames.size,0);assert.equal(timers.jobs.size,0);
  stop();
  const stopNext=subscribe();
  update({p:{confirmed:true,value:3}});stopNext();timers.paint();timers.flush();
  assert.equal(updates.length,2);assert.equal(timers.frames.size,0);assert.equal(timers.jobs.size,0);
});
test('overview spans four bounded point sets and revocation clears/stops every existing connection',()=>{
  const subscriptions=[],updates=[],failures=[],timers=clock();
  const points=Array.from({length:98},(_,i)=>({pointId:'p'+i}));
  const stop=subscribeAuxiliaryPoints({projectId:'p',activeRevisionId:'r',points},v=>updates.push(v),e=>failures.push(e),(context,update,error)=>{const record={context,update,error,stopped:false};subscriptions.push(record);return ()=>{record.stopped=true;};},timers);
  assert.deepEqual(subscriptions.map(s=>s.context.points.length),[32,32,32,2]);
  subscriptions.forEach((s,i)=>s.update({['group'+i]:{confirmed:true}}));assert.equal(updates.length,0);assert.equal(timers.jobs.size,1);timers.flush();assert.equal(Object.keys(updates.at(-1)).length,4);
  subscriptions[0].update({pending:{confirmed:true}});assert.equal(timers.jobs.size,1);
  subscriptions[2].error({status:403});assert.ok(subscriptions.every(s=>s.stopped));assert.deepEqual(updates.at(-1),{});assert.equal(failures.length,1);
  assert.equal(timers.jobs.size,0);timers.flush();subscriptions[0].update({obsolete:{confirmed:true}});assert.deepEqual(updates.at(-1),{});stop();
});
test('a burst keeps one latest display snapshot; uncertainty clears immediately and cleanup cancels pending values',()=>{
  const timers=clock(),updates=[];let update;
  const stop=subscribeAuxiliaryPoints({points:[{}]},v=>updates.push(v),()=>{},(_context,receive)=>{update=receive;return ()=>{};},timers);
  for(let value=0;value<100;value++)update({p:{confirmed:true,value}});
  assert.equal(timers.jobs.size,1);assert.equal([...timers.jobs.values()][0].ms,100);assert.equal(updates.length,0);
  timers.flush();assert.equal(updates.length,1);assert.equal(updates[0].p.value,99);
  update({p:{confirmed:true,value:100}});update({p:{confirmed:false,state:null}});
  assert.equal(updates.length,2);assert.equal(updates[1].p.confirmed,false);assert.equal(timers.jobs.size,0);
  update({p:{confirmed:true,state:{availability:'current',point:{quality:{validity:'bad'}}}}});
  assert.equal(updates.length,3);assert.equal(timers.jobs.size,0);
  update({p:{confirmed:true,state:{availability:'current',point:{quality:{validity:'good',freshness:'stale'}}}}});
  assert.equal(updates.length,4);assert.equal(timers.jobs.size,0);
  update({p:{confirmed:true,value:101}});stop();timers.flush();assert.equal(updates.length,4);
});
test('scope cleanup stops all groups and synchronous denial cannot open later groups',()=>{
  let count=0,closed=0;
  subscribeAuxiliaryPoints({points:Array(98).fill({})},()=>{},()=>{},(_context,_update,error)=>{count++;error({status:401});return ()=>closed++;});
  assert.equal(count,1);assert.equal(closed,1);
  let overLimit=false;subscribeAuxiliaryPoints({points:Array(2001).fill({})},()=>{},()=>{overLimit=true;},()=>assert.fail('over budget opened a socket'));assert.ok(overLimit);
});
test('581-point station subscribes every point in bounded groups and later-group revocation stops all groups',()=>{
 const points=Array.from({length:581},(_,i)=>({pointId:'p'+i})),subscriptions=[],updates=[];
 subscribeAuxiliaryPoints({projectId:'p',activeRevisionId:'r',points},v=>updates.push(v),()=>{},(context,update,error)=>{const item={context,update,error,closed:false};subscriptions.push(item);return()=>{item.closed=true;};});
 assert.equal(subscriptions.length,19);assert.ok(subscriptions.every(s=>s.context.points.length<=32));assert.deepEqual(subscriptions.flatMap(s=>s.context.points),points);
 subscriptions[18].error({status:403});assert.ok(subscriptions.every(s=>s.closed));assert.deepEqual(updates.at(-1),{});
});
