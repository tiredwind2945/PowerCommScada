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
const value={schemaVersion:1,projectId:'project',nodeId:'node',configRevision:'revision',availability:'current',point:{pointId:'point',value:{kind:'singlePoint',value:true},quality:{validity:'good',freshness:'fresh'},sourceTime:null,receivedTime:{seconds:'1',nanos:0}}};
const flush=async()=>{await new Promise(resolve=>setImmediate(resolve));};
let latest, error;let requests=[];const timers={scheduled:[],setTimeout(fn){this.scheduled.push(fn);return this.scheduled.length;},clearTimeout(){}};
const stop=subscribeScene(scene,'revision',state=>latest=state,reason=>error=reason,{fetch:async(url)=>{requests.push(url);return {ok:true,status:200,json:async()=>value};},WebSocket:Socket,baseUrl:'https://localhost/',timers});
await flush();assert.equal(requests.length,1);assert.equal(Socket.all.length,1);assert.equal(latest[JSON.stringify(['node','point'])].confirmed,false,'HTTP cache is not confirmed by live stream');
Socket.all[0].emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'PointState',state:value})});
assert.equal(latest[JSON.stringify(['node','point'])].confirmed,true);
Socket.all[0].emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'ResyncRequired'})});
assert.equal(latest[JSON.stringify(['node','point'])].confirmed,false);assert.equal(timers.scheduled.length,1);
stop();timers.scheduled[0]();await flush();assert.equal(requests.length,1,'unmounted scene cannot reconnect');
Socket.all=[];requests=[];
const stopMismatch=subscribeScene(scene,'new-revision',state=>latest=state,reason=>error=reason,{fetch:async()=>({ok:true,status:200,json:async()=>value}),WebSocket:Socket,baseUrl:'https://localhost/',timers});
await flush();assert.match(error.message,/版本/);assert.equal(Socket.all.length,0,'old revision must not become live');assert.equal(latest[JSON.stringify(['node','point'])].state,null);stopMismatch();
error=null;subscribeScene(scene,'revision',state=>latest=state,reason=>error=reason,{fetch:async()=>({ok:false,status:403}),WebSocket:Socket,baseUrl:'https://localhost/',timers});await flush();assert.equal(error.status,403);assert.equal(latest[JSON.stringify(['node','point'])].state,null,'revocation clears data');
const many=structuredClone(scene);many.elements=Array.from({length:33},(_,n)=>({...e,id:`e${n}`,binding:{...e.binding,pointId:`p${n}`}}));
let attempted=false;subscribeScene(many,'revision',()=>{},reason=>error=reason,{fetch:()=>{attempted=true;},WebSocket:Socket,baseUrl:'https://localhost/',timers});assert.equal(attempted,false);assert.match(error.message,/32/);
const ambiguous=structuredClone(scene);ambiguous.elements=[{...e,id:'first',binding:{...e.binding,nodeId:'a:b',pointId:'c'}},{...e,id:'second',binding:{...e.binding,nodeId:'a',pointId:'b:c'}}];
const stopAmbiguous=subscribeScene(ambiguous,'revision',state=>latest=state,()=>{}, {fetch:async()=>({ok:false,status:404}),WebSocket:Socket,baseUrl:'https://localhost/',timers});
assert.equal(Object.keys(latest).length,2,'colon-containing IDs cannot collide');stopAmbiguous();
const detail={schemaVersion:1,projectId:'project',revisionId:'revision',rowVersion:'9007199254740993',scene};
const client=createScreenClient({projectId:'project',revisionId:'draft',csrfToken:'token'},async()=>({ok:true,json:async()=>detail}));
assert.equal((await client.get('screen',true)).rowVersion,'9007199254740993');
await assert.rejects(client.get('screen',false),/范围或版本/);
console.log('screens live: authorization, revision, confirmation, resync, cleanup, 32-point bounds, exact versions OK');
