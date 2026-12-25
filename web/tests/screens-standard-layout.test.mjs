import test from 'node:test';
import assert from 'node:assert/strict';
import {createScene,validateScene} from '../features/screens/model.mjs';
import {elementBounds} from '../features/screens/geometry.mjs';
import {layoutPrimary} from '../features/screens/primary-layout.mjs';
import {primaryIssues,primaryKey} from '../features/screens/primary-references.mjs';
import {reversePrimary} from '../features/screens/primary-reverse.mjs';
import {comparePrimary} from '../features/screens/primary-compare.mjs';
import {analyzePower,traceSupply} from '../features/screens/power-analysis.mjs';
import {buildPowerNetwork} from '../features/screens/power-network.mjs';
import {layoutStandard,standardPitch,standardTapInset,standardColumnLimit} from '../features/screens/standard-layout.mjs';

// Independent fixture: the layout must consume the directory's actual links
// even if the scheme recognizer or recipe compiler changes.
function sample(counts=[6,6],spares=[]) {
  const wiring={schemaVersion:1,nodes:[],devices:[]};
  const directory={projectId:'review',stations:[{stationId:'qx'}],equipment:[],primaryWiring:wiring};
  function node(nodeId,kind='junction') {
    wiring.nodes.push({nodeId,name:nodeId,kind,stationId:'qx',voltageV:10000});
    return nodeId;
  }
  function device(equipmentId,kind,...ends) {
    directory.equipment.push({equipmentId,name:equipmentId,code:equipmentId,stationId:'qx'});
    wiring.devices.push({equipmentId,kind,terminals:ends.map((nodeId,i)=>({
      terminalId:'p'+(i+1),number:i+1,name:'端子 '+(i+1),nodeId}))});
    return equipmentId;
  }
  let index=101;
  const sections=counts.map((size,i)=>{
    const nodeId=node('bus'+(i+1),'busbar'),sourceId=node('source'+(i+1));
    const incoming={equipmentId:device('IN'+(i+1),'breaker',sourceId,nodeId),sourceId};
    const feeders=Array.from({length:size},()=>{
      const n=index++,middleId=node('j'+n),endId=node('end'+n);
      return {isolatorId:device('QS'+n,'disconnector',nodeId,middleId),
        breakerId:device('QF'+n,'breaker',middleId,endId),middleId,endId};
    });
    return {nodeId,incoming,feeders,spares:spares[i]||0};
  });
  const tieId=counts.length===2?device('SEC','breaker','bus1','bus2'):'';
  return {directory,plan:{sections,tieId}};
}

const layout=({directory,plan})=>layoutStandard(directory,'qx',plan);
const sceneFor=({elements,width,height})=>({...createScene('review','main','示例'),elements,width,height});
const role=(s,name)=>s.elements.filter(e=>e.primaryRef.role===name);
const device=(s,id)=>role(s,'device').find(e=>e.equipmentId===id);
const node=(s,id)=>role(s,'node').find(e=>e.primaryRef.nodeId===id);
const cx=e=>e.x+e.width/2,cy=e=>e.y+e.height/2;
const geometry=s=>s.elements.map(e=>[primaryKey(e),e.kind,e.x,e.y,e.width,e.height,e.rotation,e.points,e.text]);

function check(sample) {
  const before=structuredClone(sample);
  const s=layout(sample);
  assert.deepEqual(sample,before);
  const scene=sceneFor(s);
  assert.deepEqual(validateScene(scene),[]);
  assert.deepEqual(primaryIssues(scene,sample.directory),[]);
  const seen=[],taps=new Set();
  for (const e of s.elements) {
    const box=elementBounds(e);
    assert(box.left>=24 && box.top>=24 && box.right<=s.width-24 && box.bottom<=s.height-24);
    if (e.kind==='wire') {
      assert.equal(e.points.length,2);
      assert(e.points[1].x===0 || e.points[1].y===0);
      if (e.endAnchor.busRatio!==undefined) {
        const key=JSON.stringify(e.endAnchor);
        assert(!taps.has(key),'repeat bus tap '+key);
        taps.add(key);
      }
    }
    for (const b of seen) {
      if (e.startAnchor?.elementId===b.e.id || e.endAnchor?.elementId===b.e.id) continue;
      // Two leads may touch at their declared common junction only.
      if (e.endAnchor && e.endAnchor.elementId===b.e.endAnchor?.elementId && e.endAnchor.terminal===1)
        assert(box.bottom===b.top || box.top===b.bottom);
      else assert(box.right<b.left || box.left>b.right || box.bottom<b.top || box.top>b.bottom,
        primaryKey(e)+' overlaps '+primaryKey(b.e));
    }
    seen.push({...box,e});
  }
  return s;
}

test('two incomers, one horizontal tie and twelve aligned feeders round-trip all 54 terminals',()=>{
  const input=sample(),s=check(input);
  assert.deepEqual(s.issues,[]);
  assert.deepEqual([s.elements.length,role(s,'device').length,role(s,'node').length,role(s,'lead').length],[164,27,28,54]);
  const a=node(s,'bus1'),b=node(s,'bus2'),tie=device(s,'SEC');
  assert.equal(cy(a),cy(b));
  assert.equal(cy(a),cy(tie));
  assert.equal(cx(tie),(a.x+a.width+b.x)/2);
  assert.equal(tie.rotation,270);
  for (const {nodeId,incoming,feeders} of input.plan.sections) {
    const bus=node(s,nodeId),source=node(s,incoming.sourceId),main=device(s,incoming.equipmentId);
    assert(cy(source)<cy(main) && cy(main)<cy(bus));
    assert.equal(cx(source),cx(main));
    assert.equal(source.electrical.role,'node');
    for (const f of feeders) {
      const column=[device(s,f.isolatorId),node(s,f.middleId),device(s,f.breakerId),node(s,f.endId)];
      assert(column.every(e=>cx(e)===cx(column[0])));
      assert(column.every((e,i)=>cy(e)>cy(i?column[i-1]:bus)));
    }
  }
  const scene=sceneFor(s),reverse=reversePrimary(scene,input.directory,'qx');
  assert.deepEqual(reverse.issues,[]);
  assert.deepEqual(reverse.wiring,input.directory.primaryWiring);
  assert.deepEqual(comparePrimary(scene,reverse,input.directory,'qx').rows,[]);
});

test('113 is a complete adjacent column and reordering the inventory never rearranges confirmed bays',()=>{
  const twelve=check(sample()),input=sample([6,7]),thirteen=check(input);
  assert.equal(thirteen.elements.length,176);
  assert.equal(role(thirteen,'lead').length,58);
  const x=cx(device(thirteen,'QS113'));
  assert.equal(x,cx(device(thirteen,'QF113')));
  assert.equal(x,cx(device(twelve,'QS112'))+standardPitch);
  for (const e of role(twelve,'device').filter(e=>!e.equipmentId.startsWith('IN')))
    assert.equal(cx(device(thirteen,e.equipmentId)),cx(e));
  input.directory.primaryWiring.nodes.reverse();
  input.directory.primaryWiring.devices.reverse();
  input.directory.equipment.reverse();
  assert.deepEqual(geometry(layout(input)),geometry(thirteen));
});

test('spares leave whole bays at outer ends, no phantom equipment, nodes or contacts',()=>{
  for (const counts of [[1],[0],[2,1],[1,0],[0,3],[6,4]]) {
    const base=check(sample(counts)),larger=check(sample(counts,[2,3]));
    assert.equal(larger.elements.length,base.elements.length);
  }
  const s=layout(sample([2,1],[2,3])),a=node(s,'bus1'),b=node(s,'bus2');
  assert.equal(cx(device(s,'QS101'))-a.x,standardTapInset+2*standardPitch);
  assert.equal(b.x+b.width-cx(device(s,'QS103')),standardTapInset+3*standardPitch);
  const solo=layout(sample([1],[2])),single=node(solo,'bus1');
  assert.equal(single.x+single.width-cx(device(solo,'QS101')),standardTapInset+2*standardPitch);
});

test('endpoint identity dictates rotation, independent of terminal array order',()=>{
  const input=sample([1,1]);
  for (const d of input.directory.primaryWiring.devices) {
    for (const t of d.terminals) t.number=3-t.number;
    d.terminals.reverse();
  }
  const s=check(input);
  assert.equal(device(s,'SEC').rotation,90);
  for (const id of ['IN1','QS101','QF101']) assert.equal(device(s,id).rotation,180);
  assert.deepEqual(reversePrimary(sceneFor(s),input.directory,'qx').wiring,input.directory.primaryWiring);
});

test('explicit projection excludes unrelated wiring and emits a visible notice for abbreviated names',()=>{
  const input=sample();
  input.plan.sections.length=1;
  input.plan.tieId='';
  input.plan.sections[0].incoming=null;
  input.plan.sections[0].feeders.splice(1);
  input.directory.equipment.find(e=>e.equipmentId==='QS101').name='电机车间'.repeat(32);
  const s=check(input);
  assert.deepEqual(role(s,'device').map(e=>e.equipmentId),['QS101','QF101']);
  assert.equal(role(s,'node').length,3);
  assert.equal(s.issues.length,1);
  assert.match(s.issues[0],/名称已缩写/);
});

test('invalid, incomplete and oversized plans cannot generate a partial diagram',()=>{
  assert.throws(()=>layoutStandard(sample().directory,'other',sample().plan),/站点/);
  const missing=sample();
  missing.plan.sections[0].feeders[0].middleId='x';
  assert.throws(()=>layout(missing),/端子接点/);
  const duplicate=sample();
  duplicate.plan.sections[0].feeders.push(duplicate.plan.sections[0].feeders[0]);
  assert.throws(()=>layout(duplicate),/重复使用/);
  const invalid=sample();
  invalid.plan.tieId='';
  assert.throws(()=>layout(invalid),/分段断路器/);
  assert.throws(()=>layout(sample([1],[-1])),/预留/);
  assert.throws(()=>layout(sample([1],[51])),/10000/);
  assert.throws(()=>layout(sample([1,1],[24,24])),/10000/);
});

test('the last available column still fits with all feeders present and an offset incoming bay',()=>{
  assert.equal(standardColumnLimit(1),51);
  assert.equal(standardColumnLimit(2),49);
  assert.equal(role(check(sample([51])),'lead').length,206);
  assert.equal(role(check(sample([48,1])),'lead').length,202);
});

test('reflow preserves per-terminal states in split, alternate-supply, outage and unknown scenarios',()=>{
  const input=sample();
  function network(drawing) {
    const scene=sceneFor(drawing);
    for (const id of ['source1','source2']) Object.assign(node(scene,id).electrical,{role:'source',threshold:1});
    return buildPowerNetwork([{scene}],input.directory);
  }
  const old=network(layoutPrimary(input.directory,'qx')),standard=network(layout(input));
  const states=new Map(input.directory.equipment.map(d=>['device/'+d.equipmentId,'on']));
  states.set('node/source1','on');
  states.set('node/source2','on');
  for (const [in2,tie,expected] of [['on','off','live'],['off','on','live'],['off','off','dead'],['off','unknown','unknown']]) {
    states.set('device/IN2',in2);
    states.set('device/SEC',tie);
    const before=analyzePower(old,states),after=analyzePower(standard,states);
    for (const pin of before.pins) assert.equal(after.terminal(pin.item.key,pin.pin).state,pin.state);
    assert.equal(after.terminal('node/end112',1).state,expected);
    if (expected==='live') assert.equal(traceSupply(after,'node/end112',1).paths[0].source.key,
      in2==='on'?'node/source2':'node/source1');
  }
});
