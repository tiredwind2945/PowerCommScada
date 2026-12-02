import assert from 'node:assert/strict';
import {createScene,createElement} from '../features/screens/model.mjs';
import {subscribeScene} from '../features/screens/live.mjs';
import {createScreenClient} from '../features/screens/client.mjs';
const scene=createScene('project','screen','接线图');
const e=createElement('breaker');e.binding={pointId:'point',nodeId:'node',property:'state',unit:'',decimals:0,states:[]};scene.elements=[e];
class Socket {
  static all=[];
  handlers={};
  constructor(url){this.url=url;Socket.all.push(this);}
  addEventListener(name,handler){(this.handlers[name]||=[]).push(handler);}
  emit(name,value={}){for(const handler of this.handlers[name]||[])handler(value);}
  close(){this.closed=true;this.emit('close');}
}
const value={schemaVersion:1,projectId:'project',nodeId:'node',instanceId:'instance',streamId:'stream',sessionEpoch:'1',nextSequence:'2',
  configRevision:'revision',availability:'current',point:{pointId:'point',bindingId:'binding',channelId:'channel',sourceGeneration:'1',
    value:{kind:'singlePoint',value:true},quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:null},sourceTime:null,receivedTime:{seconds:'1',nanos:0}}};
const frame=states=>({data:JSON.stringify({schemaVersion:1,messageType:'PointStates',states:{schemaVersion:1,projectId:'project',points:states}})});
const item=state=>({nodeId:state.nodeId,pointId:state.point.pointId,availability:state.availability,state});
const flush=()=>new Promise(resolve=>setImmediate(resolve));
let latest,error;const requests=[];
const timers={scheduled:new Map(),id:0,setTimeout(fn){this.scheduled.set(++this.id,fn);return this.id;},clearTimeout(id){this.scheduled.delete(id);}};
const env={WebSocket:Socket,baseUrl:'https://localhost/',timers,fetch:async url=>{requests.push(url);return {ok:false,status:403,json:async()=>({message:'无权读取点集'})};}};
const start=(view,revision='revision')=>subscribeScene(view,revision,state=>latest=state,reason=>error=reason,env);
const key=node=>JSON.stringify([node,'point']);
const two={...scene,elements:[e,{...e,id:'second',binding:{...e.binding,nodeId:'other-node'}}]};
const stop=start(two);
assert.equal(Socket.all.length,1);assert.equal(requests.length,0);
const socket=Socket.all[0],url=new URL(socket.url);
assert.equal(url.pathname,'/api/v1/realtime/points/set/subscribe');
assert.deepEqual(JSON.parse(url.searchParams.get('points')),[{nodeId:'node',pointId:'point'},{nodeId:'other-node',pointId:'point'}]);
assert.equal(latest[key('node')].confirmed,false);
const other={...value,nodeId:'other-node'};
socket.emit('message',frame([item(other),item(value)]));
assert.equal(latest[key('node')].confirmed,true);assert.equal(latest[key('other-node')].state.nodeId,'other-node');
const firstPoint=latest[key('node')].state.point;
socket.emit('message',frame([item({...value,nextSequence:'3'}),{nodeId:'other-node',pointId:'point',availability:'unavailable',state:null}]));
assert.equal(latest[key('node')].state.point,firstPoint,'a partition cursor advance must not add a trend sample');
assert.equal(latest[key('node')].state.nextSequence,'3');assert.equal(latest[key('other-node')].confirmed,false);
socket.emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'ResyncRequired'})});
assert.equal(latest[key('node')].state,null);
socket.emit('message',frame([item(other),item(value)]));
assert.equal(latest[key('node')].confirmed,false,'frames from a retired connection cannot restore readings');
assert.equal(timers.scheduled.size,1);
const retry=[...timers.scheduled.values()][0];stop();retry();
assert.equal(Socket.all.length,1);assert.equal(timers.scheduled.size,0);
const stopMismatch=start(scene,'new-revision');
Socket.all.at(-1).emit('message',frame([item(value)]));assert.match(error.message,/版本/);
assert.equal(latest[key('node')].state,null);stopMismatch();
error=null;const stopDenied=start(scene);
Socket.all.at(-1).emit('close',{code:1006});await flush();
assert.equal(requests.length,1);assert.equal(new URL(requests[0],'https://localhost/').pathname,'/api/v1/realtime/points/set');
assert.equal(error.status,403);assert.equal(latest[key('node')].state,null);stopDenied();
const many={...scene,elements:Array.from({length:33},(_,n)=>({...e,id:`e${n}`,binding:{...e.binding,pointId:`p${n}`}}))};
const before=Socket.all.length;
start(many);assert.equal(Socket.all.length,before);assert.match(error.message,/32/);
const ambiguous=structuredClone(scene);ambiguous.elements=[{...e,id:'first',binding:{...e.binding,nodeId:'a:b',pointId:'c'}},{...e,id:'second',binding:{...e.binding,nodeId:'a',pointId:'b:c'}}];
const stopAmbiguous=start(ambiguous);
assert.equal(Object.keys(latest).length,2,'colon-containing IDs cannot collide');stopAmbiguous();
const detail={schemaVersion:1,projectId:'project',revisionId:'revision',rowVersion:'9007199254740993',scene};
const client=createScreenClient({projectId:'project',revisionId:'draft',csrfToken:'token'},async()=>({ok:true,json:async()=>detail}));
assert.equal((await client.get('screen',true)).rowVersion,'9007199254740993');
await assert.rejects(client.get('screen',false),/范围或版本/);
console.log('screens live: authorization, revision, confirmation, resync, cleanup, 32-point bounds, exact versions OK');
