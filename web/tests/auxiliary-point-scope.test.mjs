import test from 'node:test';
import assert from 'node:assert/strict';
import {loadAuxiliaryPointScope} from '../features/auxiliary/point-scope.mjs';
function clock(){let id=0;const jobs=new Map();return {jobs,setTimeout(fn,ms){jobs.set(++id,{fn,ms});return id;},clearTimeout(id){jobs.delete(id);},flush(){for(const [key,{fn}] of [...jobs]){jobs.delete(key);fn();}}};}
const settle=async()=>{await Promise.resolve();await Promise.resolve();};
const context={projectId:'p',revisionId:'r',pointIds:['point']};
const busy=()=>Object.assign(new Error('busy'),{status:503,code:'AUTH_BUSY'});
function fixture(resolve=async()=>[{pointId:'point'}]){
  const timers=clock(),metadata=[],readings=[],errors=[],subscriptions=[];
  const environment={timers,resolve,subscribe:(context,update,error)=>{const item={context,update,error,stopped:false};subscriptions.push(item);return()=>{item.stopped=true;};}};
  const callbacks={onMetadata:points=>metadata.push(points),onReadings:values=>readings.push(values),onError:error=>errors.push(error)};
  return {timers,metadata,readings,errors,subscriptions,start:scope=>loadAuxiliaryPointScope(scope||context,callbacks,environment)};
}
test('rapid scope changes clear readings immediately and read only the final scope after 150ms',async()=>{
  const calls=[],f=fixture(async(project,revision,ids)=>{calls.push({project,revision,ids});return ids.map(pointId=>({pointId}));});
  for(let index=0;index<12;index++)f.start({...context,pointIds:['old-'+index]})();
  const stop=f.start();assert.equal(f.readings.length,13);assert.ok(f.readings.every(values=>Object.keys(values).length===0));assert.deepEqual(calls,[]);
  assert.deepEqual([...f.timers.jobs.values()].map(job=>job.ms),[150]);f.timers.flush();await settle();
  assert.deepEqual(calls,[{project:'p',revision:'r',ids:['point']}]);assert.equal(f.subscriptions.length,1);stop();assert.equal(f.subscriptions[0].stopped,true);
});
test('late metadata or errors after cancellation cannot refill a different scope or open a socket',async()=>{
  for(const reject of [false,true]){
    let finish,signal;const f=fixture((p,r,ids,s)=>{signal=s;return new Promise((resolve,rejectValue)=>finish=()=>reject?rejectValue(busy()):resolve([{pointId:'old'}]));});
    const stop=f.start();f.timers.flush();stop();assert.equal(signal.aborted,true);finish();await settle();
    assert.deepEqual(f.metadata,[]);assert.deepEqual(f.errors,[]);assert.deepEqual(f.subscriptions,[]);assert.equal(f.timers.jobs.size,0);
  }
});
test('explicit AUTH_BUSY retries at most twice through fresh metadata calls and then subscribes',async()=>{
  let count=0;const f=fixture(async()=>{if(++count<3)throw busy();return [{pointId:'point'}];}),stop=f.start();
  f.timers.flush();await settle();assert.equal(count,1);assert.equal(f.errors.length,1);assert.equal(f.metadata.length,0);assert.deepEqual([...f.timers.jobs.values()].map(job=>job.ms),[500]);
  f.timers.flush();await settle();assert.equal(count,2);assert.deepEqual([...f.timers.jobs.values()].map(job=>job.ms),[1000]);
  f.timers.flush();await settle();assert.equal(count,3);assert.equal(f.subscriptions.length,1);stop();
});
test('retry capacity is finite and cancellation removes the pending retry',async()=>{
  const f=fixture(async()=>{throw busy();}),stop=f.start();for(let index=0;index<4;index++){f.timers.flush();await settle();}
  assert.equal(f.errors.length,3);assert.equal(f.timers.jobs.size,0);assert.equal(f.metadata.length,0);stop();
  const pending=fixture(async()=>{throw busy();}),cancel=pending.start();pending.timers.flush();await settle();assert.equal(pending.timers.jobs.size,1);cancel();pending.timers.flush();await settle();assert.equal(pending.errors.length,1);
});
test('denial, revision errors, malformed responses, network errors and other 503s do not retry',async()=>{
  for(const [status,code] of [[401,'AUTH_SESSION_INVALID'],[403,'DENIED'],[409,'REVISION'],[502,'INVALID'],[0,'NETWORK'],[503,'AUTH_UNAVAILABLE']]){
    const error=Object.assign(new Error(code),{status,code}),f=fixture(async()=>{throw error;}),stop=f.start();f.timers.flush();await settle();assert.deepEqual(f.errors,[error]);assert.equal(f.timers.jobs.size,0);assert.deepEqual(f.metadata,[]);stop();
  }
});
test('stopped sockets cannot deliver late values or errors into the next scope',async()=>{
  const f=fixture(),stop=f.start();f.timers.flush();await settle();const socket=f.subscriptions[0];socket.update({point:{confirmed:true}});assert.equal(f.readings.length,2);stop();socket.update({old:{confirmed:true}});socket.error(busy());assert.equal(f.readings.length,2);assert.deepEqual(f.errors,[]);
});
