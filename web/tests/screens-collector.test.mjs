import {discreteMeaning} from '../features/screens/equipment-status.mjs';
import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {generateCollectorPack,sampleCollectorRows,parseCollectorCsv,collectorCsvHeader} from '../features/screens/collector-generator.mjs';
import {validateScene,displayState} from '../features/screens/model.mjs';
import {inspectWiring} from '../features/screens/wiring.mjs';
import {collectorElements,collectorReadiness,elementReferences,collectorDetailIds,collectorNavigationEntries,validCollectorNavigation} from '../features/screens/collector.mjs';
import {saveScreenBatch,readScreenBatch,reconcileScreenBatch,findScreenBatches} from '../features/screens/batch-save.mjs';
import {subscribeCollector} from '../features/screens/collector-live.mjs';
const make=(rows=sampleCollectorRows())=>generateCollectorPack({projectId:'project-1',prefix:'line',stationName:'测试站',rows,source:'configured'});
const binding=(i,property='state')=>({nodeId:'node-1',pointId:`p-${i}`,property,unit:'',decimals:0,states:property==='state'?[{value:'0',label:'分',color:'#16803c',meaning:'open'},{value:'1',label:'合',color:'#c62828',meaning:'closed'}]:[]});
function boundScene(){const rows=sampleCollectorRows().map((r,i)=>({...r,equipmentId:`equipment-${i}`,bindings:Object.fromEntries(['isolator','lv1','lv2','out1','out2','voltage','current','activePower','reactivePower'].map((role,j)=>[role,binding(i*9+j,j<5?'state':'value')]))}));return make(rows).scenes[0];}
test('32 devices, 160 overview plus selected details, ordinary elements and no fake identity',()=>{
 const scene=boundScene();assert.deepEqual(validateScene(scene),[]);assert.equal(scene.collector.devices.length,32);assert.equal(elementReferences(collectorElements(scene)).length,160);assert.equal(elementReferences(collectorElements(scene,'device-1')).length,164);assert.deepEqual(collectorReadiness(scene),[]);
 assert.equal(collectorDetailIds(scene).size,128);assert.ok(scene.elements.length<2000);
 const sample=make().scenes[0];assert.ok(collectorReadiness(sample).length);assert.ok(sample.elements.every(e=>!e.binding&&!e.equipmentId));
});
test('unassociated slots remain in the drawing and do not block readiness',()=>{
 const row={...sampleCollectorRows()[0],equipmentId:'equipment-1',bindings:{},notApplicable:[]};
 const scene=make([row]).scenes[0];assert.deepEqual(collectorReadiness(scene),[]);
 const slot=scene.elements.find(e=>e.bindingSlot?.key.endsWith('-isolator'));
 assert.equal(slot.kind,'disconnector');assert.equal(slot.binding,undefined);
 slot.binding={...binding(1),states:[]};assert.match(collectorReadiness(scene).join(' '),/分\/合/);
 const omitted=make([{...row,notApplicable:['isolator']}]).scenes[0];
 assert.equal(omitted.elements.some(e=>e.bindingSlot?.key.endsWith('-isolator')),false);
});
test('line continuation does not truncate and independent generation does not mutate original',()=>{
 const rows=Array.from({length:65},(_,i)=>({...sampleCollectorRows()[0],key:`d${i}`,code:`A${i}`}));const pack=make(rows);assert.equal(pack.scenes.length,3);assert.equal(pack.scenes.reduce((n,s)=>n+s.collector.devices.length,0),65);
 pack.scenes[0].elements[0].text='人工修改';assert.notEqual(make(rows).scenes[0].elements[0].text,'人工修改');
 assert.throws(()=>make([rows[0],rows[0]]));
});
test('collector metadata rejects hidden reference overlap, broken group, required slot removal and cap overflow',()=>{
 for(const corrupt of [s=>s.collector.devices[0].anchorId='missing',s=>s.collector.devices[1].detailElementIds=s.collector.devices[0].detailElementIds,s=>s.collector.requiredElementIds.push('missing'),s=>s.collector.extra=true]){const s=boundScene();corrupt(s);assert.ok(validateScene(s).length);}
 const scene=boundScene();delete scene.collector;assert.ok(validateScene(scene).length,'288 bindings exceed the ordinary 256-point limit');
});
test('CSV preserves quoted labels and source identities without inferring polarity',()=>{
 const line='dev,A01,"A,线路",F01,e1,dual,isolator,n1,p1,false';const rows=parseCollectorCsv(collectorCsvHeader+'\r\n'+line);assert.equal(rows[0].line,'A,线路');assert.deepEqual(rows[0].bindings.isolator.states,[]);
 assert.throws(()=>parseCollectorCsv(collectorCsvHeader+'\n'+line+'\n'+line));
});
test('unbound CSV example generates two buses with fully anchored dual branches',()=>{
 const csv=readFileSync(new URL('../../contracts/screens/v1/examples/collector-unbound.csv',import.meta.url),'utf8');
 const rows=parseCollectorCsv(csv);
 assert.deepEqual(rows,sampleCollectorRows());
 const scene=make(rows).scenes[0];
 const buses=scene.elements.filter(e=>e.kind==='busbar');
 const {items,wires,issues,plain}=inspectWiring(scene);
 assert.equal(buses.length,2);
 assert.equal(wires.length,32*6);
 assert.deepEqual(issues,[]);
 assert.deepEqual(plain,[]);
 for(const [i,device] of scene.collector.devices.entries()){
  const links=wires.filter(w=>w.groupId===device.groupId);
  const bus=buses[Math.floor(i/16)];
  const taps=links.filter(w=>w.startAnchor.elementId===bus.id);
  assert.equal(taps.length,1);
  const isolator=items.get(taps[0].endAnchor.elementId);
  assert.equal(isolator.kind,'disconnector');
  assert.equal(taps[0].startAnchor.busRatio,(isolator.x+isolator.width/2-bus.x)/bus.width);
  assert.equal(taps[0].y,bus.y+bus.height/2);
  assert.equal(links.length,6);
  const slot=role=>scene.elements.find(e=>e.bindingSlot?.key===device.groupId+'-'+role);
  const expectLink=(from,terminal,to)=>assert.ok(links.some(w=>w.startAnchor.elementId===from.id
    && w.startAnchor.terminal===terminal && w.endAnchor.elementId===to.id && w.endAnchor.terminal===1));
  const transformer=items.get(device.anchorId);
  expectLink(isolator,2,transformer);
  expectLink(transformer,2,slot('lv1'));
  expectLink(transformer,3,slot('lv2'));
  assert.ok(slot('lv1').x<slot('lv2').x);
  expectLink(slot('lv1'),2,slot('out1'));
  expectLink(slot('lv2'),2,slot('out2'));
 }
});
test('omitted switches are bypassed only when a downstream device exists',()=>{
 for(const [variant,notApplicable,expected] of [
  ['single',['isolator','lv1'],['busbar → transformer','transformer T2 → out1']],
  ['dual',['lv1','out1','lv2'],['busbar → isolator','isolator T2 → threeWindingTransformer','threeWindingTransformer T3 → out2']],
  ['single',['isolator','lv1','out1'],['busbar → transformer']],
 ]){
  const scene=make([{...sampleCollectorRows()[0],variant,notApplicable}]).scenes[0];
  const {items,wires,issues,plain}=inspectWiring(scene);
  assert.deepEqual(issues,[]);
  assert.deepEqual(plain,[]);
  const label=id=>items.get(id).bindingSlot?.key.split('-').at(-1)??items.get(id).kind;
  const paths=wires.map(({startAnchor:a,endAnchor:b})=>{
   assert.equal(b.terminal,1);
   return label(a.elementId)+(a.terminal?' T'+a.terminal:'')+' → '+label(b.elementId);
  });
  assert.deepEqual(paths,expected);
 }
});
const memory=()=>{const map=new Map();return {getItem:k=>map.get(k)||null,setItem:(k,v)=>map.set(k,v),removeItem:k=>map.delete(k)};};
test('lost save response survives remount, never resends and only original operation proof unlocks',async()=>{
 const storage=memory(),context={projectId:'project-1',revisionId:'draft-1',actorUserId:'actor'},scenes=make().scenes;let calls=0,receipt;
 const client={saveBatch:async(operationId,entries)=>{calls++;receipt={schemaVersion:1,...context,operationId,revisionRowVersion:'2',screens:entries.map(e=>({screenId:e.scene.screenId,rowVersion:'1'}))};throw Object.assign(new Error('lost'),{status:0});},batchOperation:async()=>receipt};
 await assert.rejects(saveScreenBatch(client,context,scenes,'1',{storage}));const intent=readScreenBatch(context,storage);assert.ok(intent.operationId);assert.equal(intent.sha256.length,64);
 await assert.rejects(saveScreenBatch(client,context,scenes,'1',{storage}));assert.equal(calls,1);
 await reconcileScreenBatch(client,context,intent,{storage});assert.equal(readScreenBatch(context,storage),null);
});
test('missing, denied or mismatched original receipts keep the persistent save guard',async()=>{
 const storage=memory(),context={projectId:'project-1',revisionId:'draft-1',actorUserId:'actor'};
 await assert.rejects(saveScreenBatch({saveBatch:async()=>{throw new Error('connection lost');}},context,make().scenes,'1',{storage}));
 const intent=readScreenBatch(context,storage);
 for(const status of [404,403,503]){
  await assert.rejects(reconcileScreenBatch({batchOperation:async()=>{throw Object.assign(new Error('not proven'),{status});}},context,intent,{storage}));
  assert.equal(readScreenBatch(context,storage).operationId,intent.operationId);
 }
 await assert.rejects(reconcileScreenBatch({batchOperation:async()=>({schemaVersion:1,...context,operationId:'wrong-operation',revisionRowVersion:'2',screens:[{screenId:intent.screens[0].screenId,rowVersion:'1'}]})},context,intent,{storage}));
 assert.equal(readScreenBatch(context,storage).operationId,intent.operationId);
});
test('screen stream rejects sequence gaps, out-of-scope points and late callbacks',()=>{
 const scene=boundScene(),doc={scene,revisionId:'published-1',rowVersion:'1'},updates=[],errors=[],connections=[];
 class Socket{listeners={};constructor(){connections.push(this);}addEventListener(k,v){this.listeners[k]=v;}close(){this.listeners.close?.();}send(body){this.listeners.message({data:JSON.stringify(body)});}}
 const stop=subscribeCollector(doc,'device-1',v=>updates.push(v),e=>errors.push(e),{WebSocket:Socket,baseUrl:'https://example.invalid',timers:{setTimeout:()=>1,clearTimeout:()=>{}}});
 const points=elementReferences(collectorElements(scene,'device-1')).map(r=>({...r,availability:'unavailable',state:null}));const m={schemaVersion:1,messageType:'ScreenSnapshot',sequence:'1',projectId:scene.projectId,screenId:scene.screenId,revisionId:doc.revisionId,rowVersion:'1',deviceKey:'device-1',points};
 connections[0].send(m);assert.equal(Object.keys(updates.at(-1)).length,164);connections[0].send({...m,messageType:'ScreenDelta',sequence:'3',points:[]});assert.ok(errors.length);assert.deepEqual(updates.at(-1),{});stop();const n=updates.length;connections[0].send(m);assert.equal(updates.length,n);
});
test('an empty authorised screen still confirms its subscription',()=>{
 const scene=make([{...sampleCollectorRows()[0],equipmentId:'equipment-1'}]).scenes[0],updates=[];let socket;
 class Socket{listeners={};constructor(){socket=this;}addEventListener(k,v){this.listeners[k]=v;}close(){}}
 const stop=subscribeCollector({scene,revisionId:'r',rowVersion:'1'},'',(data,confirmed)=>updates.push({data,confirmed}),()=>assert.fail('empty screen should not fail'),{WebSocket:Socket,baseUrl:'https://example.invalid',timers:{setTimeout:()=>1,clearTimeout:()=>{}}});
 socket.listeners.message({data:JSON.stringify({schemaVersion:1,messageType:'ScreenSnapshot',sequence:'1',projectId:scene.projectId,screenId:scene.screenId,revisionId:'r',rowVersion:'1',deviceKey:'',points:[]})});
 assert.deepEqual(updates.at(-1),{data:{},confirmed:true});stop();
});

test('explicit single point polarity aliases and every bad quality remain distinct',()=>{
 const b=binding(1);b.states[0].meaning='closed';b.states[1].meaning='open';
 const reading={confirmed:true,state:{availability:'current',point:{value:{kind:'singlePoint',value:true},quality:{validity:'good',freshness:'fresh',test:false,substituted:false}}}};
 assert.equal(discreteMeaning(b,reading),'open');reading.state.point.value.value=false;assert.equal(discreteMeaning(b,reading),'closed');
 for(const patch of [{validity:'bad'},{validity:'suspect'},{freshness:'stale'},{test:true},{substituted:true}])assert.equal(discreteMeaning(b,{...reading,state:{...reading.state,point:{...reading.state.point,quality:{...reading.state.point.quality,...patch}}}}),'unknown');
 for(const value of ['intermediate','indeterminate'])assert.ok(['intermediate','invalid'].includes(discreteMeaning(b,{...reading,state:{...reading.state,point:{...reading.state.point,value:{kind:'doublePoint',value}}}})));
});
test('global recovery discovery is actor/project scoped and invalid input never creates intent',async()=>{
 const storage=memory();
 const keys=new Map();storage.getItem=k=>keys.get(k)||null;storage.setItem=(k,v)=>keys.set(k,v);storage.removeItem=k=>keys.delete(k);storage.key=i=>[...keys.keys()][i];Object.defineProperty(storage,'length',{get:()=>keys.size});
 const context={actorUserId:'actor',projectId:'project-1',revisionId:'draft-1'};storage.setItem('powercomm.screenBatch.v1:actor:project-1:draft-2',JSON.stringify({...context,revisionId:'draft-2',operationId:'op',screens:[]}));
 assert.equal(findScreenBatches(context,storage)[0].revisionId,'draft-2');assert.equal(findScreenBatches({...context,actorUserId:'other'},storage).length,0);
 await assert.rejects(saveScreenBatch({},context,[],'1',{storage}));assert.equal(readScreenBatch(context,storage),null);
});

test('storage failure is explicitly pre-dispatch and cannot become an unknown operation',async()=>{
 const storage={getItem:()=>null,setItem:()=>{throw new Error('quota');}};let called=false;
 await assert.rejects(saveScreenBatch({saveBatch:()=>{called=true;}},{actorUserId:'a',projectId:'project-1',revisionId:'r'},make().scenes,'1',{storage}),e=>e.screenBatchNotSubmitted===true);assert.equal(called,false);
});

test('device search index crosses pages and stations without merging equal device codes',()=>{
 const scene=make().scenes[0],other={schemaVersion:1,stationName:'另一站',devices:[{key:'device-1',code:'A01',line:'A线',branchBox:'F01'}]};
 assert.ok(validCollectorNavigation(other));const entries=collectorNavigationEntries({screens:[{screenId:'other',collectorNavigation:other}]},scene);
 assert.equal(entries.length,33);assert.equal(entries[0].screenId,scene.screenId);assert.equal(entries[32].screenId,'other');assert.equal(entries[32].code,entries[0].code);
 assert.equal(validCollectorNavigation({...other,devices:[...other.devices,...other.devices]}),false);
});

test('template provenance keeps explicitly omitted slots and rejects repeated codes in the same line',()=>{
 const rows=sampleCollectorRows();rows[0].variant='single';rows[0].notApplicable=['voltage'];const scene=make(rows).scenes[0];
 assert.deepEqual(scene.collector.generation.rows[0].notApplicable,['voltage','lv2','out2']);assert.deepEqual(validateScene(scene),[]);
 scene.collector.generation.rows[0].notApplicable.push('unknown');assert.ok(validateScene(scene).length);
 rows[1].code=rows[0].code;assert.throws(()=>make(rows),/编号重复/);
 rows[1].code=` ${rows[0].code} `;rows[1].line=` ${rows[0].line} `;assert.throws(()=>make(rows),/编号重复/);
 const longRows=sampleCollectorRows();longRows[0].key='x'.repeat(64);const slots=make(longRows).scenes[0].elements.filter(e=>e.bindingSlot).map(e=>e.bindingSlot.key);assert.equal(new Set(slots).size,slots.length);
 const omitted=sampleCollectorRows();omitted[0].variant='single';omitted[0].bindings={lv2:binding(2)};assert.throws(()=>make(omitted),/不会静默丢弃/);
 omitted[0].variant='dual';omitted[0].notApplicable=['lv2'];assert.throws(()=>make(omitted),/不会静默丢弃/);
 omitted[0].bindings={};omitted[0].notApplicable=['isolator','lv1'];const without=make(omitted).scenes[0];assert.deepEqual(validateScene(without),[]);assert.equal(without.elements.filter(e=>e.groupId===without.collector.devices[0].groupId&&e.bindingSlot?.key.endsWith('-isolator')).length,0);
});
test('a silent connection expires and late frames cannot restore valid state while closing',()=>{
 const scene=boundScene(),updates=[],errors=[],jobs=new Map();let serial=0,socket;
 class Socket{listeners={};constructor(){socket=this;}addEventListener(k,v){this.listeners[k]=v;}close(){this.closed=true;}}
 const stop=subscribeCollector({scene,revisionId:'r',rowVersion:'1'},'',v=>updates.push(v),e=>errors.push(e),{WebSocket:Socket,baseUrl:'https://example.invalid',timers:{setTimeout:f=>{jobs.set(++serial,f);return serial;},clearTimeout:id=>jobs.delete(id)}});
 jobs.values().next().value();assert.ok(socket.closed);assert.ok(errors.length);assert.deepEqual(updates.at(-1),{});
 const n=updates.length;socket.listeners.message({data:JSON.stringify({schemaVersion:1,messageType:'ScreenSnapshot',sequence:'1',projectId:scene.projectId,screenId:scene.screenId,revisionId:'r',rowVersion:'1',deviceKey:'',points:elementReferences(collectorElements(scene)).map(r=>({...r,availability:'unavailable',state:null}))})});assert.equal(updates.length,n);stop();
});

test('an old socket error cannot clear a replacement connection snapshot',()=>{
 const scene=boundScene(),updates=[],connections=[],jobs=new Map();let serial=0;
 class Socket{listeners={};constructor(){connections.push(this);}addEventListener(k,v){this.listeners[k]=v;}close(){this.listeners.close?.();}}
 const stop=subscribeCollector({scene,revisionId:'r',rowVersion:'1'},'',v=>updates.push(v),()=>{},{WebSocket:Socket,baseUrl:'https://example.invalid',timers:{setTimeout:f=>{jobs.set(++serial,f);return serial;},clearTimeout:id=>jobs.delete(id)}});
 connections[0].close();const reconnect=jobs.values().next().value;jobs.clear();reconnect();
 connections[1].listeners.message({data:JSON.stringify({schemaVersion:1,messageType:'ScreenSnapshot',sequence:'1',projectId:scene.projectId,screenId:scene.screenId,revisionId:'r',rowVersion:'1',deviceKey:'',points:elementReferences(collectorElements(scene)).map(r=>({...r,availability:'unavailable',state:null}))})});
 const n=updates.length;assert.equal(Object.keys(updates.at(-1)).length,160);connections[0].listeners.error();assert.equal(updates.length,n);stop();
});
