import assert from 'node:assert/strict';
import test from 'node:test';
import {createScene,createElement,moveElements,validateScene} from '../features/screens/model.mjs';
import {planPrimaryUpdate} from '../features/screens/primary-update.mjs';
import {planStandardUpdate} from '../features/screens/standard-update.mjs';
import {primaryIssues} from '../features/screens/primary-references.mjs';
import {reversePrimary} from '../features/screens/primary-reverse.mjs';
import {anchorPosition} from '../features/screens/wire-anchors.mjs';
import {addDrawingLayer,editorLayers,changeDrawingLayer} from '../features/screens/drawing-layers.mjs';
import {connectPorts} from '../features/screens/wiring.mjs';
import {standardPitch} from '../features/screens/standard-layout.mjs';

const blank=()=>createScene('review','main','单母线分段');
function sample(extra=0,split=true) {
  const wiring={schemaVersion:1,nodes:[],devices:[]},equipment=[];
  const directory={projectId:'review',stations:[{stationId:'s'}],equipment,primaryWiring:wiring};
  function addNode(nodeId,kind='junction') {
    wiring.nodes.push({stationId:'s',nodeId,kind,voltageV:10000,name:nodeId});
    return nodeId;
  }
  function add(equipmentId,from,to,kind='breaker') {
    equipment.push({equipmentId,stationId:'s',code:equipmentId,name:equipmentId,category:kind});
    const terminals=[from,to].map((nodeId,i)=>({number:i+1,terminalId:'p'+(i+1),name:'T'+(i+1),nodeId}));
    wiring.devices.push({equipmentId,kind,terminals});
    return equipmentId;
  }
  const sections=(split?[1,2]:[1]).map(n=>{
    const nodeId=addNode('bus'+n,'busbar'),sourceId=addNode('source'+n);
    return {nodeId,incoming:{equipmentId:add('IN'+n,sourceId,nodeId),sourceId},feeders:[],spares:0};
  });
  const tieId=split?add('SEC','bus1','bus2'):'';
  for (let n=101;n<=(extra?113:112);n++) {
    const section=sections[(n===113?extra:n<=106?1:sections.length)-1];
    const middleId=addNode('j'+n),endId=addNode('end'+n);
    section.feeders.push({middleId,endId,isolatorId:add('QS'+n,section.nodeId,middleId,'disconnector'),
      breakerId:add('QF'+n,middleId,endId)});
  }
  return {directory,plan:{sections,tieId}};
}

const run=(scene,{directory,plan},options)=>planStandardUpdate(scene,directory,'s',plan,options);
const find=(scene,id,role='device')=>scene.elements.find(e=>e.primaryRef?.role===role &&
  (e.equipmentId || e.primaryRef.nodeId)===id);
const wire=(scene,id,pin=1)=>scene.elements.find(e=>e.primaryRef?.role==='lead' &&
  e.equipmentId===id && e.startAnchor.terminal===pin);
const cx=e=>e.x+e.width/2;
const cy=e=>e.y+e.height/2;
const local=(...ids)=>({mode:'local',feederIds:new Set(ids)});

test('standard placement and reverse extraction keep model identities and connections',()=>{
  const s=sample(),base=structuredClone(s);
  const result=run(blank(),s),scene=result.scene;
  assert.equal(scene.elements.length,164);
  assert.deepEqual([result.deviceCount,result.nodeCount,result.connected],[27,28,54]);
  assert.deepEqual(validateScene(scene),[]);
  assert.deepEqual(primaryIssues(scene,s.directory),[]);
  assert.deepEqual(reversePrimary(scene,s.directory,'s').wiring,s.directory.primaryWiring);
  assert.deepEqual(s,base);
  assert.deepEqual(run(structuredClone(scene),s).changes,[]);
  assert.deepEqual(run(scene,s,{mode:'reflow'}).changes,[]);
});

test('extension at either outer end preserves old taps, fixed points, wiring, labels and bindings',()=>{
  for (const [n,split] of [[2,true],[1,true],[1,false]]) {
    const source=sample(0,split),expanded=sample(n,split);
    const s=run(blank(),source).scene;
    find(s,'QF101','deviceLabel').text='改名后';
    const breaker=find(s,'QF101');
    breaker.stroke='#bd4545';
    breaker.binding={nodeId:'node',pointId:'p',property:'state',unit:'',decimals:0,states:[]};
    const before=structuredClone(s);
    const result=run(s,expanded);
    assert.deepEqual(s,before);
    const scene=result.scene;
    const bus=find(scene,'bus'+n,'node'),prior=find(s,'bus'+n,'node');
    assert.equal(bus.width,prior.width+standardPitch);
    assert.equal(scene.elements.length,s.elements.length+12);
    assert.equal(result.connected,split?58:54);
    assert.equal(cx(find(scene,'QF113')),cx(find(scene,'QS113')));
    const outward=split && n===1;
    assert.equal(cx(find(scene,'QS113')),cx(find(s,outward?'QS101':'QS112'))+(outward?-1:1)*standardPitch);
    for (const e of before.elements) {
      const other=scene.elements.find(v=>v.id===e.id);
      if (e.id===bus.id) continue;
      if (e.endAnchor?.elementId!==bus.id) assert.deepEqual(other,e);
      else {
        assert.deepEqual(other.points,e.points);
        assert.ok(Math.abs(anchorPosition(prior,e.endAnchor).x-anchorPosition(bus,other.endAnchor).x)<1e-5);
      }
    }
    assert.deepEqual(primaryIssues(scene,expanded.directory),[]);
    assert.deepEqual(run(scene,expanded).changes,[]);
    assert.deepEqual(run(scene,expanded,local('QF113')).changes,[]);
  }
});

test('an existing spare is consumed without moving or resizing any existing objects',()=>{
  const original=sample();
  original.plan.sections[1].spares=2;
  const before=run(blank(),original).scene;
  const result=run(before,sample(2));
  assert.equal(result.changes.length,12);
  assert.deepEqual(result.scene.elements.slice(0,before.elements.length),before.elements);
  assert.equal(wire(result.scene,'QS113').points.length,2);
  assert.deepEqual(run(result.scene,sample(2),local('QF113')).changes,[]);
});

test('whole scheme reflow converts a generic diagram and preserves artist-provided properties and IDs',()=>{
  const s=sample(),scene=planPrimaryUpdate(blank(),s.directory,'s').scene;
  const label=find(scene,'QF102','deviceLabel'),oldWire=wire(scene,'QF102');
  label.text='手工修改';
  oldWire.stroke='#3366aa';
  const source=find(scene,'source1','node');
  source.electrical={...source.electrical,role:'source',threshold:200};
  const canvas=structuredClone(scene);
  assert.throws(()=>run(scene,sample(2)),/重排/);
  const result=run(scene,s,{mode:'reflow'});
  const updated=result.scene;
  assert.ok(result.requiresReview);
  assert.deepEqual(scene,canvas);
  assert.equal(cy(find(updated,'bus1','node')),cy(find(updated,'bus2','node')));
  assert.equal(find(updated,'QF102','deviceLabel').text,label.text);
  assert.equal(wire(updated,'QF102').stroke,oldWire.stroke);
  assert.equal(wire(updated,'QF102').id,oldWire.id);
  assert.deepEqual(find(updated,'source1','node').electrical,source.electrical);
  assert.deepEqual(run(updated,s,{mode:'reflow'}).changes,[]);
  assert.deepEqual(primaryIssues(updated,s.directory),[]);
});

test('local alignment restores the selected feeder with its own tap and leaves other moved objects alone',()=>{
  const s=sample(),initial=run(blank(),s).scene;
  const shifted=moveElements(initial,[find(initial,'QF104').id,find(initial,'QF107').id],22,3,false);
  const before=structuredClone(shifted);
  assert.deepEqual(run(shifted,s).changes,[]);
  const {scene,connected}=run(shifted,s,local('QF104'));
  assert.equal(connected,4);
  assert.deepEqual(find(scene,'QF104'),find(initial,'QF104'));
  assert.deepEqual(find(scene,'QF107'),find(before,'QF107'));
  assert.deepEqual(wire(scene,'QF107'),wire(before,'QF107'));
  assert.deepEqual(wire(scene,'QS104').endAnchor,wire(before,'QS104').endAnchor);
  assert.deepEqual(shifted,before);
  assert.deepEqual(run(scene,s,local('QF104')).changes,[]);
  assert.throws(()=>run(shifted,s,local()),/请选择/);
  assert.throws(()=>run(blank(),s,local('QF104')),/母线|先补缺/);
});

test('fresh diagrams are placed together on a writable layer clear of existing artwork',()=>{
  const before=addDrawingLayer(blank(),'新图');
  const manual={...createElement('text',200,240),width:500,text:'保留的手绘图元'};
  before.elements.push(manual);
  const result=run(before,sample(),{layers:editorLayers(before,'layer-1')});
  assert.equal(result.scene.elements[0],manual);
  assert(result.scene.elements.slice(1).every(e=>e.drawingLayerId==='layer-1'));
  assert.deepEqual(validateScene(result.scene),[]);
  assert.deepEqual(run(result.scene,sample()).changes,[]);
  const expanded=run(result.scene,sample(2));
  assert.equal(cx(find(expanded.scene,'QS113'))-cx(find(expanded.scene,'QS112')),standardPitch);
});

test('extension reprojects manual taps in both orientations and respects locks, hidden groups and missing space',()=>{
  const original=run(blank(),sample()).scene;
  const bus=find(original,'bus2','node');
  const manual=createElement('junction',bus.x+bus.width*.17-5,140);
  const tap={...createElement('wire'),...connectPorts(bus,.17,manual,1)};
  original.elements.push(manual,tap);
  const after=run(original,sample(2)).scene;
  const moved=after.elements.find(e=>e.id===tap.id);
  assert.deepEqual(moved.points,tap.points);
  assert.notEqual(moved.startAnchor.busRatio,tap.startAnchor.busRatio);
  const updated=find(after,'bus2','node');
  assert.deepEqual(anchorPosition(updated,moved.startAnchor),anchorPosition(bus,tap.startAnchor));
  for (const control of [{locked:true},{hidden:true}]) {
    const scene=changeDrawingLayer(addDrawingLayer(original,'手工布线'),'layer-1',control);
    const protectedWire={...tap,drawingLayerId:'layer-1'};
    scene.elements=scene.elements.map(e=>e===tap?protectedWire:e);
    assert.throws(()=>run(scene,sample(2)),/受保护/);
  }
  const wall={...createElement('rectangle',cx(find(original,'QS112'))+standardPitch-20,300),width:180,height:240};
  original.elements.push(wall);
  assert.throws(()=>run(original,sample(2)),/空间/);
});

test('reflow refuses to disconnect external wiring, change protected layers or invert terminal identity',()=>{
  const s=sample();
  const before=planPrimaryUpdate(blank(),s.directory,'s').scene;
  const frozen=changeDrawingLayer(addDrawingLayer(before,'其他图层'),'base',{locked:true});
  assert.throws(()=>run(frozen,s,{mode:'reflow'}),/受保护/);
  const n=find(before,'end103','node'),manual=createElement('motor',2700,880);
  const external={...createElement('wire'),...connectPorts(n,1,manual,1)};
  const linked={...before,elements:[...before.elements,manual,external]};
  assert.throws(()=>run(linked,s,{mode:'reflow'}),/外部接线/);
  const changed=sample();
  const qf=changed.directory.primaryWiring.devices.find(e=>e.equipmentId==='QF102');
  for (const t of qf.terminals) t.number=3-t.number;
  assert.throws(()=>run(before,changed,{mode:'reflow'}),/图模同步/);
  assert.throws(()=>run({...before,projectId:'other'},s),/同一工程/);
});

test('omitting a bay does not delete it, and a missing managed lead is restored by its terminal identity',()=>{
  const s=sample();
  const scene=run(blank(),s).scene;
  const partial=structuredClone(s);
  partial.plan.sections[1].feeders.pop();
  assert.deepEqual(run(scene,partial).changes,[]);
  const missing=wire(scene,'QS105');
  const reduced={...scene,elements:scene.elements.filter(e=>e.id!==missing.id)};
  const result=run(reduced,s);
  assert.deepEqual(result.changes.map(c=>c.action),['接入']);
  assert.deepEqual(wire(result.scene,'QS105').primaryRef,missing.primaryRef);
  assert.deepEqual(primaryIssues(result.scene,s.directory),[]);
  assert.deepEqual(run(result.scene,s).changes,[]);
});

test('adding only missing parts leaves an existing generic arrangement alone and flags inconsistent old taps',()=>{
  const s=sample(),old=planPrimaryUpdate(blank(),s.directory,'s').scene;
  const kept=run(old,s);
  assert.equal(kept.scene,old);
  assert.equal(kept.changes.length,0);
  assert.ok(kept.issues.some(message=>message.includes('重排')));
  const initial=run(blank(),s).scene;
  const shifted=structuredClone(s);
  const a=shifted.plan.sections[0].feeders.shift();
  shifted.plan.sections[1].feeders.push(a);
  shifted.directory.primaryWiring.devices.find(d=>d.equipmentId===a.isolatorId).terminals[0].nodeId='bus2';
  assert.throws(()=>run(initial,shifted),/图模同步/);
  assert.throws(()=>run(initial,shifted,{mode:'reflow'}),/图模同步/);
  assert.throws(()=>run(initial,shifted,local(a.breakerId)),/图模同步/);
});

test('a coincident hand wire does not authorize a duplicate conductor, even at a shared node',()=>{
  const s=sample(),scene=run(blank(),s).scene;
  const managed=wire(scene,'QF101',2);
  const {primaryRef,equipmentId,...plain}=managed;
  const manual={...scene,elements:scene.elements.map(e=>e===managed?plain:e)};
  assert.deepEqual(validateScene(manual),[]);
  assert.throws(()=>run(manual,s,local('QF101')),/先补缺/);
  assert.throws(()=>run(manual,s),/重叠|交叉/);
  assert.throws(()=>run(manual,s,{mode:'reflow'}),/重叠|交叉/);
});
