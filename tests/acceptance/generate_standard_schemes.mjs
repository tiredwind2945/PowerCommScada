import assert from 'node:assert/strict';
import {writeFileSync} from 'node:fs';
import {validateDirectory} from '../../web/features/equipment/model.mjs';
import {createScene,validateScene} from '../../web/features/screens/model.mjs';
import {initialScheme,previewStandard,resizeFeeders} from '../../web/features/screens/standard-editor.mjs';
import {suggestStandard} from '../../web/features/screens/standard-schemes.mjs';

const measured=process.argv[3]==='--measurements';
const projectId=measured?'measured-wiring-project':'standard-wiring-project',stationId='qx';
const points=new Map(),nodeId='standard-node';
const roles=[['position','开关位置','single_point',''],['current','电流','analog','A'],['power','有功功率','analog','kW']];
const device=(code,category='breaker')=>({
  equipmentId:code,stationId,areaId:'',name:code,code,category,description:'',
  configurationStatus:'pending',attributeDefinitions:[],attributeValues:[],slots:[],pointBindings:[]
});
// Both devices for the future thirteenth feeder exist before the first joint save.
const equipment=[device('IN1'),device('IN2'),device('SEC')];
for (let i=101;i<=113;i++) {
  const breaker=device('QF'+i);
  if (measured) for (const [slotId,name,type,unit] of roles) {
    const pointId=breaker.equipmentId+'-'+slotId;
    breaker.slots.push({slotId,name,allowedPointTypes:[type],unit,required:true});
    breaker.pointBindings.push({slotId,pointId,bindingId:'slot-'+pointId});
    points.set(pointId,{pointId,name:i+' '+name,nodes:[nodeId],type,unit});
  }
  equipment.push(device('QS'+i,'disconnector'),breaker);
}
const original={schemaVersion:1,projectId,stations:[{stationId,name:'青溪站',code:'QX',description:''}],areas:[],equipment};
const base=createScene(projectId,'main','标准方案单母线分段');
assert.deepEqual(validateDirectory(original),[]);

async function addMeasurements(result,count,previous) {
  const {matchStandardPoints}=await import('../../web/features/screens/standard-matching.mjs');
  const {placeStandardMeasurements}=await import('../../web/features/screens/standard-measurements.mjs');
  const requests=[],choices=new Map();
  for (let i=101;i<=100+count;i++) for (const [role] of roles) {
    const equipmentId='QF'+i,key=equipmentId+'-'+role;
    requests.push({key,equipmentId,role});
    if (role==='position' && i>100+previous)
      choices.set(key,{slotId:role,pointId:key,nodeId,polarity:'normal'});
  }
  const rows=matchStandardPoints({scene:result.scene,directory:result.candidate,stationId,points,requests,choices});
  assert.equal(rows.length,count*3);
  assert.equal(rows.filter(r=>r.status==='kept').length,previous*3);
  const assignments=rows.filter(r=>r.assignment).map(r=>r.assignment);
  assert.equal(assignments.length,(count-previous)*3);
  const display=placeStandardMeasurements(result.scene,result.plan,assignments);
  assert.deepEqual(validateScene(display.scene),[]);
  const readings=display.scene.elements.filter(e=>e.binding);
  assert.equal(readings.length,count*3);
  for (const {key,equipmentId,role} of requests) {
    const e=readings.find(item=>item.equipmentId===equipmentId && item.bindingSlot?.key===role);
    assert(e,key);
    assert.equal(e.kind,role==='position'?'breaker':'value');
    assert.equal(e.binding.pointId,key);
    assert.equal(e.binding.nodeId,nodeId);
    assert.equal(e.binding.unit,points.get(key).unit);
    if (role==='position') assert.deepEqual(e.binding.states.map(s=>s.meaning).sort(),['closed','open']);
  }
  assert.equal(display.scene.elements.length,count*16+20);
  return {...result,scene:display.scene,changes:[...result.changes,...display.changes]};
}

async function generate(scene,directory,count,previous=0) {
  let {plan}=initialScheme(directory,stationId);
  if (count===13) plan=resizeFeeders(plan,1,7);
  plan=suggestStandard(directory,stationId,plan);
  const result=previewStandard({directory,stationId,scene,plan,mode:'append',build:true});
  assert.deepEqual(validateDirectory(result.candidate),[]);
  assert.deepEqual(validateScene(result.scene),[]);
  assert.deepEqual(result.candidate.equipment,original.equipment);
  assert.equal(result.connected,count*4+6);
  assert.equal(result.scene.elements.filter(e=>e.primaryRef?.role==='lead').length,result.connected);
  assert.equal(result.scene.elements.length,count*12+20+(measured?previous*4:0));
  return measured?addMeasurements(result,count,previous):result;
}

const first=await generate(base,original,12);
const expanded=await generate(first.scene,first.candidate,13,12);
for (const item of first.scene.elements.filter(e=>e.binding))
  assert.deepEqual(expanded.scene.elements.find(e=>e.id===item.id),item);
const repeat=await generate(expanded.scene,expanded.candidate,13,13);
assert.deepEqual(repeat.changes,[]);
assert.deepEqual(repeat.candidate,expanded.candidate);
assert.deepEqual(repeat.scene,expanded.scene);
if (measured) {
  const {adoptStandard,replaceScheme,schemeDevices}=await import('../../web/features/screens/scheme-versions.mjs');
  const snapshot=adoptStandard(expanded.candidate,stationId,expanded.scene,'青溪站 13 回');
  assert.equal(schemeDevices(snapshot).flatMap(d=>d.slots || []).length,39);
  expanded.candidate=replaceScheme(expanded.candidate,snapshot);
  assert.deepEqual(validateDirectory(expanded.candidate),[]);
}
writeFileSync(process.argv[2],JSON.stringify({
  ...(measured && {points:[...points.values()]}),
  original,base,first:first.candidate,generated:first.scene,second:expanded.candidate,expanded:expanded.scene
}),{flag:'wx'});
