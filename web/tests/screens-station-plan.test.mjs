import test from 'node:test';
import assert from 'node:assert/strict';
import catalog from '../../contracts/equipment/v1/primary-wiring.example.json' with {type:'json'};
import original from '../../contracts/screens/v1/examples/primary-wiring.scene.json' with {type:'json'};
import {prepareStation,selectStation} from '../features/screens/station-plan.mjs';
import {retargetPrimaryLead} from '../features/screens/primary-references.mjs';
import {createScene} from '../features/screens/model.mjs';

const station='station-1';
function changeDirectory() {
  const d=structuredClone(catalog);
  d.primaryWiring.devices[2].terminals[0].nodeId='bus-10';
  return d;
}
const sheet=screenId=>({...structuredClone(original),screenId});
const main=sheet('main');
const source=(scenes,directory=catalog)=>({records:scenes.map(scene=>({scene,rowVersion:'2'})),
  base:{directory,rowVersion:'3'},points:new Map()});
const plan=(scenes,options={})=>prepareStation(source(scenes),station,
  {kind:'model',local:scenes[0],candidate:changeDirectory(),...options});
const wire=scene=>scene.elements.find(e=>e.equipmentId==='m1' && e.primaryRef?.role==='lead');

test('station preview preserves input and requires every inconsistent copy, never writes the overview',()=>{
  const peer=sheet('peer'), overview=createScene(main.projectId,'overview','总览');
  const inputs=[main,peer,overview], saved=structuredClone(inputs);
  const prepared=plan(inputs);
  const partial=selectStation(prepared,new Set(['main']));
  assert.equal(partial.ready,false);
  assert(partial.report.issues.some(i=>i.code==='terminalConflict'));
  const all=selectStation(prepared);
  assert.equal(all.ready,true);
  assert.equal(all.joint,true);
  assert.deepEqual([...all.proposed.keys()],['main','peer']);
  for (const row of all.updated) {
    assert.equal(wire(row.scene).endAnchor.elementId,'node-bus-10');
    assert.equal(wire(row.before).endAnchor.elementId,'node-motor-in');
    assert.equal(row.rowVersion,'2');
  }
  assert.deepEqual(inputs,saved);
});

test('leave a partial sheet partial unless filling missing leads was requested',()=>{
  const peer=sheet('partial');
  peer.elements=peer.elements.filter(e=>e!==wire(peer));
  const untouched=selectStation(plan([main,peer]));
  assert.equal(untouched.ready,true);
  assert(!untouched.proposed.has('partial'));
  const filled=selectStation(plan([main,peer],{fill:true}));
  assert.equal(filled.ready,true);
  assert.equal(wire(filled.proposed.get('partial')).primaryRef.nodeId,'bus-10');
});

test('renaming a model terminal preserves a drawn pin on the second sheet',()=>{
  const candidate=changeDirectory();
  candidate.primaryWiring.devices[2].terminals[0].terminalId='T01';
  const p=selectStation(plan([main,sheet('peer')],{candidate}));
  assert.equal(p.ready,true);
  assert.equal(wire(p.proposed.get('peer')).primaryRef.terminalId,'T01');
});

test('locked secondary drawing is not silently skipped when it would become invalid',()=>{
  const locked=sheet('locked');
  locked.drawingLayers=[{id:'base',name:'接线',hidden:false,locked:true}];
  const prepared=plan([main,locked]);
  assert.equal(prepared.errors[0].screenId,'locked');
  assert(!selectStation(prepared).ready);
});

test('review local rewiring with all station peers and refuse to overwrite it from a divergent model',()=>{
  const local=retargetPrimaryLead(main,'lead-m1-in','node-bus-10');
  const records=source([main,sheet('peer')]);
  const prepared=prepareStation(records,station,{local});
  assert.equal(prepared.joint,true);
  assert.equal(prepared.candidate.primaryWiring.devices[2].terminals[0].nodeId,'bus-10');
  assert.equal(selectStation(prepared).ready,true);
  assert(!selectStation(prepared,new Set(['peer'])).ready);
  const divergent=changeDirectory();
  divergent.primaryWiring.devices[2].terminals[0].nodeId='';
  assert(!selectStation(plan([main],{local,candidate:divergent})).ready);
});

test('port voltage propagation requires reciprocal endpoints with consistent model voltage',()=>{
  const a=sheet('a'), b=sheet('b'), candidate=structuredClone(catalog);
  b.elements=b.elements.filter(e=>e.id==='node-bus-110');
  for (const [scene,peer] of [[a,b],[b,a]]) {
    const node=scene.elements.find(e=>e.id==='node-bus-110');
    node.electrical={...node.electrical,role:'port',peerId:node.id};
    node.linkScreenId=peer.screenId;
  }
  candidate.primaryWiring.nodes[0].voltageV=220000;
  const prepared=plan([a,b],{candidate});
  const p=selectStation(prepared);
  assert.equal(p.ready,true);
  for (const next of p.proposed.values()) assert.equal(next.elements[0].electrical.voltageV,220000);
  assert.equal(p.updated.length,2);
  assert.equal(selectStation(prepared,new Set(['a'])).ready,false);
  delete b.elements[0].primaryRef;
  const conflict=plan([a,b],{candidate});
  assert.match(conflict.errors[0].message,/对端电压/);
  assert(!selectStation(conflict).ready);
});

test('saved model drift only requires screen updates, too many rows cannot form a joint batch',()=>{
  const rows=Array.from({length:17},(_,i)=>sheet('s'+i));
  const oversize=selectStation(plan(rows));
  assert.equal(oversize.ready,false);
  assert.match(oversize.blockers.join(' '),/16 张/);
  const repairs=prepareStation(source(rows.slice(0,2),changeDirectory()),station,{local:rows[0]});
  const p=selectStation(repairs);
  assert.equal(p.joint,false);
  assert.equal(p.ready,true);
  assert.equal(p.updated.length,2);
  assert(!p.report.issues.some(i=>i.severity==='error'));
});
