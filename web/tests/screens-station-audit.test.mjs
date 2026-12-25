import test from 'node:test';
import assert from 'node:assert/strict';
import source from '../../contracts/screens/v1/examples/primary-wiring.scene.json' with {type:'json'};
import catalog from '../../contracts/equipment/v1/primary-wiring.example.json' with {type:'json'};
import {auditStation,portImpact} from '../features/screens/station-audit.mjs';
import {retargetPrimaryLead} from '../features/screens/primary-references.mjs';
import {createScene,createElement,validateScene} from '../features/screens/model.mjs';

const stationId = 'station-1';
const equipment = structuredClone(catalog.equipment).map(e => ({...e,configurationStatus:'ready'}));
const directory = {...structuredClone(catalog),equipment};
const sheet = (id,keep=() => true) => ({...structuredClone(source),screenId:id,name:id,
  elements:structuredClone(source.elements.filter(keep))});
const bare = id => createScene(source.projectId,id,id);
const doc = scene => ({scene,rowVersion:'2',revisionId:'draft',revisionRowVersion:'5'});
const audit = (scenes,options,d=directory) => auditStation(scenes.map(doc),d,stationId,options);
const issues = (result,code) => result.issues.filter(i => i.code===code);
const hits = result => new Map(result.impacts.map(i => [i.screenId,i]));
const rewire = scene => retargetPrimaryLead(scene,'lead-m1-in','node-bus-10');
const adjusted = () => {
  const d=structuredClone(directory);
  d.primaryWiring.devices[2].terminals[0].nodeId='bus-10';
  return d;
};
function pair(scene,peer,key,voltageV=10000) {
  function attach(doc,other) {
    doc.elements.push({...createElement('junction',920,205),id:key,linkScreenId:other.screenId,
      electrical:{role:'port',peerId:key,terminal:1,voltageV}});
  }
  attach(scene,peer);attach(peer,scene);
}
function embed(scene,peer) {
  scene.elements.push({...createElement('rectangle',920,125),linkScreenId:peer.screenId,panel:{type:'embed'}});
}

test('partial sheets contribute distinct leads, nodes and symbols to one station',() => {
  const left = sheet('left',e => e.equipmentId!=='m1');
  const right = sheet('right',e => e.equipmentId==='m1' || e.primaryRef.nodeId==='motor-in' && e.primaryRef.role==='node');
  const partial = sheet('partial',e => e.primaryRef.role!=='lead');
  for (const scene of [left,right,partial]) assert.deepEqual(validateScene(scene),[]);
  const report=audit([left,right,partial]);
  assert.deepEqual(report.issues,[]);
  assert.deepEqual(report.screenIds,['left','right','partial']);
  assert.deepEqual(report.impacts,[]);
  assert.deepEqual(report.coverage,{devices:3,deviceCount:3,nodes:3,nodeCount:3,leads:5,leadCount:5});
  const only=audit([left,partial]);
  assert.equal(issues(only,'missingLead').length,1);
  assert.equal(issues(only,'missingLead')[0].severity,'warning');
  assert.equal(only.coverage.leads,4);
  assert(!only.issues.some(i => i.severity==='error'));
});

test('an isolated device or node and an undrawn model are station findings, even without a sheet',() => {
  const d = structuredClone(directory);
  d.primaryWiring.devices[2].terminals[0].nodeId='';
  d.primaryWiring.nodes.push({...d.primaryWiring.nodes[0],nodeId:'reserve'});
  const report=audit([],{},d);
  assert.equal(issues(report,'isolatedNode').length,1);
  assert.equal(issues(report,'missingNode').length,4);
  assert.equal(issues(report,'isolatedDevice').length,1);
  assert.equal(issues(report,'missingPrimaryDevice').length,3);
  assert.equal(issues(report,'missingLead').length,4);
  assert(report.issues.every(i => i.screenId==='' && i.elementId==='' && i.severity==='warning'));
});

test('conflicting copies of a single pin flag all affected sheets, independent of element IDs or captions',() => {
  const original = sheet('A'), modified = rewire(sheet('B'));
  const third = sheet('C',e => e.equipmentId==='t1' && e.primaryRef.role==='device');
  modified.elements.find(e => e.id==='lead-m1-in').id='lead2';
  const report=audit([original,modified,third]);
  assert.deepEqual(issues(report,'terminalConflict').map(i => i.screenId),['A','B']);
  assert.equal(report.coverage.leads,4);
  assert.equal(issues(report,'primaryMismatch')[0].elementId,'lead2');
  assert.equal(issues(report,'primaryMismatch')[0].screenId,'B');
  assert.deepEqual(new Set(hits(report).keys()),new Set(['A','B']));
  modified.elements.find(e => e.id==='lead2').primaryRef.terminalId='other-pin';
  assert.equal(issues(audit([original,modified]),'terminalConflict').length,2);
  assert.equal(audit([original,modified]).coverage.leads,4);
});

test('a proposed repair is assessed against the proposed directory, touching both old and new node sheets',() => {
  const original = sheet('root');
  const old = sheet('old',e => e.id==='node-motor-in');
  const next = sheet('next',e => e.id==='node-bus-10');
  const unrelated = sheet('unrelated',e => e.id==='node-bus-110');
  const candidate=adjusted();
  const records=[original,old,next,unrelated];
  const snapshot=structuredClone(records);
  const stale=audit(records,{candidate});
  assert.equal(issues(stale,'primaryMismatch').length,1);
  const after=audit(records,{candidate,proposed:new Map([['root',rewire(original)]])});
  assert.deepEqual(after.issues,[]);
  assert.deepEqual(after.impacts.map(r => r.screenId),['root','old','next']);
  assert(after.impacts.every(r => r.kind==='direct' && r.reasons.some(m => m.includes('T1'))));
  assert.deepEqual(records,snapshot);
  const reordered=structuredClone(directory);
  reordered.primaryWiring.devices.reverse();
  reordered.primaryWiring.devices.at(-1).terminals.reverse();
  assert.deepEqual(audit(records,{candidate:reordered}).impacts,[]);
});

test('port rings are traversed once, embed effects flow up only, and navigation is not a dependency',() => {
  const root = sheet('A'), peer = bare('B'), far = bare('C'), middle = bare('D'), upper = bare('E'), nav = bare('F');
  pair(root,peer,'p1');pair(peer,far,'p2');pair(far,root,'p3');
  embed(middle,peer);embed(upper,middle);
  nav.elements.push({...createElement('text'),linkScreenId:root.screenId});
  const sheets=[root,peer,far,middle,upper,nav];
  for (const scene of sheets) assert.deepEqual(validateScene(scene),[]);
  const result=audit(sheets,{candidate:adjusted(),proposed:new Map([['A',rewire(root)]])});
  assert.deepEqual(result.issues,[]);
  assert.deepEqual(result.screenIds,['A']);
  const impacts=hits(result);
  assert.equal(result.impacts.length,5);
  assert.equal(impacts.get('A').kind,'direct');
  assert.equal(impacts.get('B').kind,'port');
  assert.equal(impacts.get('C').kind,'port');
  assert.equal(impacts.get('D').kind,'embed');
  assert.deepEqual(impacts.get('E').via,['A','B','D']);
  assert(!impacts.has('F'));
});

test('reciprocity, missing peer and voltage are checked even when the directory has not changed',() => {
  const a=sheet('A'), b=bare('B'), c=bare('C');
  pair(a,b,'p1');
  assert.deepEqual(audit([a,b]).issues,[]);
  assert.equal(issues(audit([a]),'invalidPort').length,1);
  b.elements[0].electrical.voltageV=35000;
  assert.equal(issues(audit([a,b]),'invalidPort').length,2);
  b.elements[0].electrical.voltageV=10000;
  b.elements[0].electrical.peerId='wrong-port';
  assert.equal(issues(audit([a,b]),'invalidPort').length,2);
  b.elements[0].electrical.peerId='p1';
  pair(b,c,'p2');
  const updated=structuredClone(b);
  updated.elements.at(-1).electrical.voltageV=12000;
  const fail=audit([a,b,c],{proposed:new Map([['B',updated]])});
  assert.deepEqual(issues(fail,'invalidPort').map(i => i.screenId),['B','C']);
});

test('proposed disconnection retains before-image reachability',() => {
  const a=sheet('A'), b=bare('B');
  pair(a,b,'P');
  const update=new Map([['A',sheet('A')],['B',bare('B')]]);
  const report=audit([a,b],{proposed:update});
  assert(!issues(report,'invalidPort').length);
  assert(hits(report).has('B'));
});

test('multi-station scopes never match by caption, device code, or voltage',() => {
  const d=structuredClone(directory);
  d.stations.push({...d.stations[0],stationId:'remote',code:'other'});
  d.equipment.push({...d.equipment[2],equipmentId:'remoteDevice',stationId:'remote'});
  d.primaryWiring.devices.push({kind:'motor',equipmentId:'remoteDevice',terminals:[
    {terminalId:'in',number:1,nodeId:'remoteNode',name:'电源侧'}]});
  d.primaryWiring.nodes.push({...d.primaryWiring.nodes[1],stationId:'remote',nodeId:'remoteNode'});
  const remote=bare('other');
  remote.elements.push({...createElement('motor'),equipmentId:'remoteDevice',primaryRef:{schemaVersion:1,role:'device'}},
    {...createElement('busbar'),primaryRef:{schemaVersion:1,role:'node',nodeId:'remoteNode'},
      electrical:{role:'node',voltageV:35000,terminal:0}});
  const mixed=sheet('mixed');
  mixed.elements.push(...remote.elements);
  const local=audit([mixed,remote],{},d);
  assert.deepEqual(local.issues,[]);
  assert.deepEqual(local.screenIds,['mixed']);
  assert.deepEqual(local.impacts,[]);
  const illegal=retargetPrimaryLead(mixed,'lead-m1-in',remote.elements[1].id);
  assert.equal(issues(audit([illegal,remote],{},d),'crossStation').length,1);
  const other=auditStation([doc(mixed),doc(remote)],d,'remote');
  assert.equal(issues(other,'primaryMismatch').length,2);
  assert.equal(issues(other,'missingLead').length,1);
});

test('legacy slots audit structural drift with or without a granted point catalogue',() => {
  const d=structuredClone(directory);
  const eq=d.equipment[0];
  eq.slots=[{slotId:'U',name:'电压',allowedPointTypes:['analog'],required:true,unit:'kV'}];
  eq.pointBindings=[{slotId:'U',pointId:'voltage',bindingId:'b'}];
  const old=bare('legacy');
  const e={...createElement('value'),equipmentId:'t1',modelRef:{schemaVersion:1,role:'slotValue',slotId:'gone',baseline:'0000000000000000'},
    binding:{pointId:'stale',nodeId:'source',property:'value',unit:'kV',states:[],decimals:1}};
  old.elements.push(e);
  assert.equal(issues(audit([old],{},d),'missingSlot').length,1);
  e.modelRef.slotId='U';
  assert.equal(issues(audit([old],{},d),'slotMismatch').length,1);
  e.binding.pointId='voltage';
  assert(!audit([old],{},d).issues.some(i => i.severity==='error'));
  const unavailable=audit([old],{points:new Map()},d);
  assert.equal(issues(unavailable,'unavailableBinding').length,1);
  const points=new Map([['voltage',{pointId:'voltage',nodes:['other'],type:'analog',unit:'kV'}]]);
  assert.equal(issues(audit([old],{points},d),'invalidSource').length,1);
  points.get('voltage').nodes=['source'];
  assert(!audit([old],{points},d).issues.some(i => i.severity==='error'));
});

test('reject stale or out-of-project input instead of returning a partial station report',() => {
  const a=sheet('A'), b=sheet('B');
  assert.throws(() => audit([a,a]),/重复/);
  assert.throws(() => audit([a],{candidate:{...directory,projectId:'other'}}),/工程/);
  assert.throws(() => audit([a],{proposed:new Map([['B',b]])}),/范围/);
  assert.throws(() => audit([a],{proposed:new Map([['A',b]])}),/版本/);
  assert.throws(() => auditStation([doc(a),{...doc(b),revisionRowVersion:'6'}],directory,stationId),/版本/);
});

test('explicit anchor identity and coordinates are checked before counting a lead',() => {
  const stale=sheet('stale');
  const wire=stale.elements.find(e => e.id==='lead-m1-in');
  wire.x+=20;
  let result=audit([stale]);
  assert.equal(issues(result,'invalidPrimaryRef')[0].elementId,wire.id);
  assert.equal(result.coverage.leads,4);
  wire.x-=20;
  wire.startAnchor.terminal=2;
  result=audit([stale]);
  assert.equal(issues(result,'invalidPrimaryRef').length,1);
  assert.equal(result.coverage.leads,4);
});

test('retired chains retain station evidence independently of element and drawing order',() => {
  const d=structuredClone(directory);
  d.stations.push({...d.stations[0],stationId:'remote',code:'Z'});
  d.primaryWiring.nodes=d.primaryWiring.nodes.filter(n => n.nodeId==='bus-110');
  d.primaryWiring.devices=d.primaryWiring.devices.filter(e => e.equipmentId==='t1');
  d.primaryWiring.devices[0].terminals[1].nodeId='';
  d.equipment=d.equipment.filter(e => e.equipmentId==='t1');
  const old=sheet('removed');
  old.elements.reverse();
  const far=sheet('far',e => e.id==='node-motor-in');
  const report=audit([far,old],{},d);
  assert.deepEqual(report.screenIds,['far','removed']);
  assert(issues(report,'primaryMismatch').some(i => i.screenId==='far'));
  const other=auditStation([doc(old),doc(far)],d,'remote');
  assert.deepEqual(other.screenIds,[]);
  assert.deepEqual(other.issues,[]);
});

test('a removed node or device is still in scope after a complete repair without stale findings',() => {
  const original=sheet('before');
  const candidate=structuredClone(directory);
  candidate.primaryWiring.devices.pop();
  const fixed=sheet('before',e => e.equipmentId!=='m1');
  const pending=audit([original],{candidate});
  assert(issues(pending,'primaryMismatch').length>0);
  const done=audit([original],{candidate,proposed:new Map([['before',fixed]])});
  assert.deepEqual(done.issues,[]);
  assert.equal(done.impacts[0].kind,'direct');
  assert.equal(done.coverage.devices,2);
});

test('a proposed voltage revision affects both paired ports and one-sided acceptance is rejected',() => {
  const a=sheet('A'), b=sheet('B',e => e.id==='node-bus-110');
  for (const [current,other] of [[a,b],[b,a]]) {
    const port=current.elements.find(e => e.id==='node-bus-110');
    port.electrical={...port.electrical,role:'port',peerId:port.id};
    port.linkScreenId=other.screenId;
  }
  const candidate=structuredClone(directory);
  candidate.primaryWiring.nodes[0].voltageV=220000;
  const proposed=new Map();
  for (const scene of [a,b]) {
    const changed=structuredClone(scene);
    changed.elements[0].electrical.voltageV=220000;
    proposed.set(scene.screenId,changed);
    const report=audit([a,b],{candidate,proposed});
    if (scene===a) {
      assert.equal(issues(report,'invalidPort').length,2);
      assert.equal(issues(report,'primaryMismatch').length,1);
    } else {
      assert.deepEqual(report.issues,[]);
      assert.equal(report.impacts.length,2);
    }
  }
});

test('port edits distinguish new reachability, removed paths, embedded ancestors and redundant routes',()=>{
  const a=bare('A'), b=bare('B'), c=bare('C'), parent=bare('D');
  pair(b,c,'bc');
  embed(parent,c);
  const [left,right]=structuredClone([a,b]);
  pair(left,right,'ab');
  const baseline=[a,b,c,parent].map(doc), updates=[left,right].map(doc);
  const connected=portImpact(baseline,updates);
  assert.equal(connected.before,0);
  assert.equal(connected.after,2);
  assert.equal(hits(connected).get('C').change,'新增通路');
  assert.equal(hits(connected).get('D').change,'');
  assert.equal(hits(connected).get('D').kind,'embed');
  const disconnected=portImpact([left,right,c,parent].map(doc),baseline.slice(0,2));
  assert.equal(hits(disconnected).get('C').change,'失去通路');
  pair(a,c,'ac');
  left.elements.push(structuredClone(a.elements.at(-1)));
  const alternate=portImpact(baseline,updates);
  assert.equal(alternate.before,2);
  assert.equal(alternate.after,2);
  assert(!alternate.impacts.some(i=>i.change));
  assert.throws(()=>portImpact(baseline,[updates[0],{...updates[1],rowVersion:'1'}]),/版本/);
  assert.throws(()=>portImpact(baseline,[updates[0],doc(b)]),/互指/);
});
