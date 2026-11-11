import test from 'node:test';import assert from 'node:assert/strict';
import {createWorkspaceReminder} from '../features/alarms/workspace-reminder.mjs';
const record=()=>({rule:{projectId:'p',configRevision:'r',ruleId:'a'},state:{active:true,acknowledged:false,synchronized:true,indeterminate:false,occurrenceId:'o'}});
const flush=async()=>{for(let i=0;i<8;i++)await Promise.resolve();};
function harness(read){let clock=0,id=0,sounds=0,expired=0;const timers=new Map(),views=[];
 const monitor=createWorkspaceReminder({read,onChange:v=>views.push(v),onSound:()=>sounds++,onExpired:()=>expired++,now:()=>clock,schedule:(fn,ms)=>{timers.set(++id,{fn,at:clock+ms});return id;},cancel:key=>timers.delete(key)});
 return {monitor,views,get sounds(){return sounds;},get expired(){return expired;},async advance(ms){clock+=ms;for(const [key,item]of [...timers])if(item.at<=clock){timers.delete(key);item.fn();}await flush();},timers};
}
test('single scoped poller preserves two observations and sound cooldown across view rerenders',async()=>{
 let reads=0;const h=harness(async()=>{reads++;return {states:[record()]};});h.monitor.start();await flush();assert.equal(reads,1);assert.equal(h.sounds,0);assert.equal(h.monitor.snapshot().count,1);
 h.monitor.start();await h.advance(5000);assert.equal(reads,2);assert.equal(h.sounds,1);
 await h.advance(5000);assert.equal(h.sounds,1);h.monitor.stop();assert.equal(h.monitor.snapshot().count,null);await h.advance(30000);assert.equal(reads,3);
});
test('stop and disposal reject late responses even when transport ignores abort',async()=>{
 let resolve;const h=harness(()=>new Promise(r=>resolve=r));h.monitor.start();h.monitor.stop();resolve({states:[record()]});await flush();assert.equal(h.monitor.snapshot().count,null);assert.equal(h.sounds,0);assert.equal(h.timers.size,0);
 h.monitor.dispose();h.monitor.start();await flush();assert.equal(h.timers.size,0);
});
test('hidden document resets observation baseline and resumes without immediate sound',async()=>{
 const h=harness(async()=>({states:[record()]}));h.monitor.start();await flush();await h.advance(5000);assert.equal(h.sounds,1);
 h.monitor.suspend(true);assert.equal(h.monitor.snapshot().status,'paused');assert.equal(h.monitor.snapshot().count,null);await h.advance(60000);assert.equal(h.sounds,1);
 h.monitor.suspend(false);await flush();assert.equal(h.sounds,1);await h.advance(5000);assert.equal(h.sounds,2);h.monitor.dispose();
});
test('permission loss stops reads, clears counts and only 401 expires the session',async()=>{
 for(const status of [401,403]){let denied=false;const h=harness(async()=>{if(denied)throw {status};return {states:[record()]};});h.monitor.start();await flush();denied=true;await h.advance(5000);assert.equal(h.monitor.snapshot().status,'denied');assert.equal(h.monitor.snapshot().enabled,false);assert.equal(h.monitor.snapshot().count,null);assert.equal(h.expired,status===401?1:0);assert.equal(h.timers.size,0);h.monitor.suspend(true);h.monitor.suspend(false);assert.equal(h.monitor.snapshot().status,'denied');h.monitor.stop();assert.equal(h.monitor.snapshot().status,'off');}
});
test('timeout bounds hung requests and clears count rather than showing zero',async()=>{
 let reads=0;const h=harness(async()=>{if(++reads===2)return new Promise(()=>{});return {states:[record()]};});h.monitor.start();await flush();await h.advance(5000);await h.advance(10000);assert.equal(h.monitor.snapshot().status,'unavailable');assert.equal(h.monitor.snapshot().count,null);
 await h.advance(5000);assert.equal(reads,3);assert.equal(h.sounds,0);h.monitor.dispose();
});
test('duplicate rules and failed reads reset baseline; shelved alarms never ring',async()=>{
 let states=[record(),record()];const h=harness(async()=>({states}));h.monitor.start();await flush();assert.equal(h.monitor.snapshot().status,'unavailable');states=[{...record(),state:{...record().state,shelvingActive:true}}];await h.advance(5000);await h.advance(5000);assert.equal(h.monitor.snapshot().count,0);assert.equal(h.sounds,0);h.monitor.dispose();
});
