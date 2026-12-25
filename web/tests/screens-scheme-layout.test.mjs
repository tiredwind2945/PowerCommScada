import test from 'node:test';
import assert from 'node:assert/strict';
import {createScene,createElement,validateScene} from '../features/screens/model.mjs';
import {primaryIssues} from '../features/screens/primary-references.mjs';
import {buildScheme,suggestScheme,compileScheme} from '../features/screens/scheme-compiler.mjs';
import {planSchemeDrawing,schemePointPlan} from '../features/screens/scheme-layout.mjs';
import {parallelBusCrossings} from '../features/screens/scheme-crossings.mjs';
import {placeStandardMeasurements} from '../features/screens/standard-measurements.mjs';
import {editScheme,adoptStandard} from '../features/screens/scheme-versions.mjs';
import {addDrawingLayer,assignLayer,changeDrawingLayer} from '../features/screens/drawing-layers.mjs';

const blank=()=>createScene('p','screen','接线图');
function example(templateId,overrides={}) {
  const draft=buildScheme({templateId,stationId:'s',voltageV:110000,version:2,
    feeders:[3,2],incoming:true,transformer:'threeWindingTransformer',pt:true,earth:true,...overrides});
  const equipment=draft.bays.flatMap(b=>b.devices.map(d=>({
    equipmentId:d.code,code:d.code,name:d.code,stationId:'s',description:'',areaId:'',category:d.kind,
    slots:[],pointBindings:[],attributeDefinitions:[],attributeValues:[],configurationStatus:'ready'
  })));
  const dir={schemaVersion:1,projectId:'p',stations:[{stationId:'s',code:'s',name:'本站',description:''}],areas:[],equipment};
  return compileScheme(dir,suggestScheme(dir,draft));
}
function readings(scheme) {
  const units={current:'A',power:'kW',reactive:'kvar',voltage:'kV'};
  return scheme.bays.flatMap(b=>b.devices.filter(d=>d.role==='breaker').flatMap(({equipmentId})=>
    Object.entries(units).map(([role,unit])=>({equipmentId,role,slotId:'slot-'+role,binding:{
      pointId:equipmentId+'-'+role,nodeId:'src',unit,property:'value',decimals:2,states:[]
    }}))));
}

for (const template of ['single','sectioned','double','innerBridge','outerBridge']) {
  test(template+' renders every primary terminal once, follows actual winding pins and fits meter blocks',()=>{
    const {directory,scheme}=example(template);
    const draw=(scene,mode)=>planSchemeDrawing(scene,directory,scheme,{mode});
    const result=draw(blank()),{scene}=result;
    assert.equal(result.deviceCount,directory.primaryWiring.devices.length);
    assert.equal(result.connected,directory.primaryWiring.devices.flatMap(d=>d.terminals).length);
    assert.equal(result.nodeCount,directory.primaryWiring.nodes.length);
    assert.deepEqual(validateScene(scene),[]);
    assert.deepEqual(primaryIssues(scene,directory),[]);
    assert.equal(parallelBusCrossings(scene.elements).size,template==='double'?7:0);
    const assignments=readings(scheme);
    const measured=placeStandardMeasurements(scene,schemePointPlan(scheme),assignments);
    assert.equal(measured.changes.length,assignments.length);
    assert.equal(draw(measured.scene).scene,measured.scene);
    assert.equal(draw(measured.scene,'reflow').scene,measured.scene);
  });
}

function upgrade(template,adopt=false) {
  const base=example(template,{version:1,voltageV:adopt?10000:110000,pt:false,earth:false,
    transformer:template.endsWith('Bridge')?'transformer':'none'});
  const drawn=planSchemeDrawing(blank(),base.directory,base.scheme);
  const scene=placeStandardMeasurements(drawn.scene,schemePointPlan(base.scheme),readings(base.scheme)).scene;
  const directory=structuredClone(base.directory);
  const line={...directory.equipment.find(d=>d.code==='QS101'),name:'新增线路隔离',code:'QS101L',equipmentId:'QS101L'};
  directory.equipment.push(line);
  if (adopt) delete directory.primaryWiring.schemes;
  const previous=adopt?adoptStandard(directory,'s',scene):base.scheme;
  const feeder=previous.bays.find(b=>b.kind==='feeder' && b.name==='101');
  const draft=editScheme(directory,previous,{upgradeIds:new Set([feeder.bayId])});
  const result=compileScheme(directory,suggestScheme(directory,draft));
  const update=(page,options)=>planSchemeDrawing(page,result.directory,result.scheme,{previous,...options});
  return {scene,update,...result};
}

for (const template of ['sectioned','double','innerBridge']) {
  test(template+' upgrades a single v1 feeder with its measured values and preserves hand edits',()=>{
    const {scene,update,directory,scheme}=upgrade(template,template==='sectioned');
    scene.elements.find(e=>e.equipmentId==='QF101' && e.primaryRef?.role==='deviceLabel').text='原画面改名';
    const rows=scene.elements.filter(e=>e.equipmentId==='QF101' && e.groupId?.startsWith('std-'));
    assert.equal(rows.length,8);
    for (const e of rows) {e.x+=3;e.y+=6;}
    const saved=structuredClone(scene),result=update(scene);
    assert.deepEqual(saved,scene);
    assert.equal(result.changes.length,14);
    assert.equal(scheme.bays.filter(b=>b.version===2).length,1);
    assert.deepEqual(primaryIssues(result.scene,directory),[]);
    for (const e of scene.elements) {
      const next=result.scene.elements.find(n=>n.id===e.id);
      assert.deepEqual(next,rows.includes(e)?{...e,y:e.y+156}:e,e.id);
    }
    assert.equal(update(result.scene).scene,result.scene);
    assert.equal(update(result.scene,{mode:'reflow'}).scene,result.scene);
    let locked=addDrawingLayer(scene,'保护');
    locked=assignLayer(locked,[rows[0].id],'layer-1');
    locked=changeDrawingLayer(locked,'layer-1',{locked:true});
    assert.throws(()=>update(locked),/保护/);
    const block=createElement('text',rows[1].x,rows[1].y+156);
    assert.throws(()=>update({...scene,elements:[...scene.elements,block]}),/重叠|交叉|遮挡|无法接线/);
  });
}

test('double bus crossings are insulated, never a tap, and consecutive wide symbols clear the next column',()=>{
  const {scheme,directory}=example('double',{transformer:'transformer',earth:false,pt:false,feeders:[1,0]});
  const {scene}=planSchemeDrawing(blank(),directory,scheme);
  const crossed=parallelBusCrossings(scene.elements);
  assert.equal(crossed.size,3);
  const lead=scene.elements.find(e=>e.equipmentId==='QS101' && crossed.has(e.id));
  const {busId,path}=crossed.get(lead.id);
  assert.match(path,/Q/);
  assert.notEqual(lead.endAnchor.elementId,busId);
  const bus=scene.elements.find(e=>e.id===busId);
  assert.equal(parallelBusCrossings([...scene.elements,{...createElement('wire'),
    endAnchor:{elementId:bus.id,busRatio:(lead.x-bus.x)/bus.width}}]).has(lead.id),false);
  assert.equal(parallelBusCrossings(scene.elements.filter(e=>e.equipmentId!=='SEC')).size,0);
  const pt=example('double',{transformer:'none',earth:false,pt:true,feeders:[0,0]});
  assert.deepEqual(validateScene(planSchemeDrawing(blank(),pt.directory,pt.scheme).scene),[]);
});

test('reversed selector pins retain IDs when regenerating a missing lead at an insulated crossing',()=>{
  const {scheme,directory}=example('double',{transformer:'none',pt:false,earth:false});
  const selector=directory.primaryWiring.devices.find(d=>d.equipmentId==='QS101');
  const [a,b]=selector.terminals;
  [a.nodeId,b.nodeId]=[b.nodeId,a.nodeId];
  const role=scheme.bays.flatMap(b=>b.devices).find(d=>d.equipmentId===selector.equipmentId);
  role.terminals=selector.terminals.map(({terminalId,nodeId})=>({terminalId,nodeId}));
  const draw=scene=>planSchemeDrawing(scene,directory,scheme);
  const {scene}=draw(blank());
  const member=scene.elements.filter(e=>e.equipmentId===selector.equipmentId);
  const wire=member.find(e=>e.primaryRef?.terminalId===b.terminalId);
  assert.equal(member.find(e=>e.kind==='disconnector').rotation,180);
  assert.equal(wire.startAnchor.terminal,2);
  assert(parallelBusCrossings(scene.elements).has(wire.id));
  const partial={...scene,elements:scene.elements.filter(e=>e.id!==wire.id)};
  const result=draw(partial);
  assert.equal(result.changes.length,1);
  const repaired=result.scene.elements.at(-1);
  assert.deepEqual({...repaired,id:wire.id},wire);
  assert.equal(draw(result.scene).scene,result.scene);
  const {primaryRef,equipmentId,...manual}=wire;
  assert.throws(()=>draw({...partial,elements:[...partial.elements,manual]}),/手工接线/);
});
