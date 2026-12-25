import test from 'node:test';
import assert from 'node:assert/strict';
import {matchStandardPoints} from '../features/screens/standard-matching.mjs';
import {discreteMeaning} from '../features/screens/equipment-status.mjs';
import {createElement,createScene,validateScene} from '../features/screens/model.mjs';
import {validateDirectory} from '../features/equipment/model.mjs';

const stationId='east', equipmentId='qf-101';
function fixture() {
  const scene=createScene('project','main','10 kV');
  const device={equipmentId,stationId,areaId:'',name:'101 断路器',code:'QF101',category:'breaker',
    description:'',configurationStatus:'pending',attributeDefinitions:[],attributeValues:[],slots:[],pointBindings:[]};
  const directory={schemaVersion:1,projectId:'project',stations:[{stationId,name:'东站',code:'east',description:''}],areas:[],equipment:[device]};
  const breaker={...createElement('breaker'),equipmentId,primaryRef:{schemaVersion:1,role:'device'}};
  scene.elements.push(breaker);
  const points=new Map();
  function slot(slotId,name,unit,type='analog',nodes=['alpha']) {
    const pointId='p-'+slotId;
    device.slots.push({slotId,name,unit,allowedPointTypes:[type],required:false});
    device.pointBindings.push({slotId,bindingId:'bind-'+slotId,pointId});
    const point={pointId,name:'同名点',type,unit,nodes};
    points.set(pointId,point);
    return point;
  }
  const run=(roles,choices=new Map())=>matchStandardPoints({directory,stationId,scene,points,choices,
    requests:roles.map(role=>({key:role,role,equipmentId}))});
  const match=(role,choice)=>run([role],choice?new Map([[role,choice]]):undefined)[0];
  return {scene,device,breaker,directory,points,slot,run,match};
}

test('canonical slot roles and IDs resolve to exact authorized points regardless of order or duplicate names',()=>{
  const {scene,directory,slot,run}=fixture();
  slot('S-4','母线电压','kV');
  slot('reactivePower','人工名称','kvar');
  slot('S-2','有功功率','MW');
  slot('current','电流','A');
  slot('pos','开关双点','','double_point');
  assert.deepEqual(validateDirectory(directory),[]);
  const original=structuredClone({scene,directory});
  const rows=run(['position','power','current','voltage','reactive']);
  assert.equal(rows[0].status,'choose');
  assert(rows[0].autoPolarity);
  assert(!rows[0].assignment);
  assert.deepEqual(rows.slice(1).map(({status,assignment:a})=>[status,a.slotId,a.binding.pointId,a.binding.unit]),
    [['unique','S-2','p-S-2','MW'],['unique','current','p-current','A'],['unique','S-4','p-S-4','kV'],['unique','reactivePower','p-reactivePower','kvar']]);
  assert.deepEqual({scene,directory},original);
});

test('absent slots, unbound slots, missing authorization and empty sources remain unassigned',()=>{
  const {match,slot,device,points}=fixture();
  const p=slot('S1','额定电流','A');
  p.name='电流';
  assert.equal(match('current').status,'missing');
  device.slots[0].name='电流';
  p.nodes=[];
  assert.match(match('current').reason,/来源/);
  points.clear();
  const denied=match('current');
  assert.equal(denied.status,'missing');
  assert.deepEqual(denied.options,[]);
  assert(!denied.assignment);
  assert(!denied.reason.includes(p.pointId));
  device.pointBindings=[];
  assert.match(match('current').reason,/尚未绑定/);
});

test('a mismatched slot, unit, type, station or scope cannot be forced through a manual choice',()=>{
  const f=fixture();
  const point=f.slot('current','电流','A'),slot=f.device.slots[0];
  const choice=f.match('current').options[0];
  for (const [unit,type,allowed] of [['kA','analog',['analog']],['A','counter',['counter']],['A','analog',['single_point']]]) {
    Object.assign(point,{unit,type});
    slot.allowedPointTypes=allowed;
    assert.equal(f.match('current').status,'conflict');
    assert(!f.match('current',choice).assignment);
  }
  slot.allowedPointTypes=['analog'];
  point.unit=slot.unit='kW';
  assert.equal(f.match('current').status,'conflict');
  slot.name='有功功率';
  for (const r of f.run(['current','power'])) assert.equal(r.status,'conflict');
  f.device.stationId='another';
  assert.match(f.match('current').reason,/站点/);
  f.device.stationId=stationId;
  f.breaker.kind='disconnector';
  assert.equal(f.match('current').status,'conflict');
  f.scene.projectId='foreign';
  assert.throws(()=>f.match('current'),/工程/);
});

test('phase-specific and multiple slots are never chosen by array order, including partial visibility',()=>{
  const f=fixture();
  f.slot('a-1','Ia','A');
  const lone=f.match('current');
  assert.equal(lone.status,'choose');
  assert.match(lone.reason,/相别/);
  f.slot('a-2','B 相电流','A');
  f.slot('ic','C 相电流','A');
  const multiple=f.match('current');
  assert.equal(multiple.options.length,3);
  assert(!multiple.assignment);
  const selected=f.match('current',multiple.options[1]);
  assert.equal(selected.status,'selected');
  assert.equal(selected.assignment.slotId,'a-2');
  f.points.clear();
  f.slot('rms','电流','A');
  const partial=f.match('current');
  assert.equal(partial.options.length,1);
  assert.equal(partial.status,'choose');
  assert.match(partial.reason,/权限/);
  assert.equal(f.match('current',multiple.options[1]).status,'conflict');
});

test('source selection pins the slot, point and node, rejecting stale or mixed identities',()=>{
  const f=fixture();
  const p=f.slot('power','有功','kW','analog',['a','b']);
  const row=f.match('power');
  assert.equal(row.status,'choose');
  assert(!row.assignment);
  const option=row.options[1];
  assert.equal(f.match('power',option).assignment.binding.nodeId,'b');
  for (const key of ['slotId','pointId','nodeId']) assert.equal(f.match('power',{...option,[key]:'unknown'}).status,'conflict');
  p.nodes=['a'];
  assert.equal(f.match('power',option).status,'conflict');
  p.nodes=['a','a'];
  assert.equal(f.match('power').status,'conflict');
});

test('shared points across devices require an explicit choice, including a single authorized source',()=>{
  const f=fixture();
  f.slot('position','位置','','single_point');
  const other=structuredClone(f.device);
  Object.assign(other,{equipmentId:'qf102',code:'QF102'});
  other.pointBindings[0].bindingId='unique';
  f.directory.equipment.push(other);
  assert.deepEqual(validateDirectory(f.directory),[]);
  const row=f.match('position');
  assert.equal(row.status,'choose');
  assert(!row.autoPolarity);
  assert.match(row.reason,/多个设备/);
  assert.equal(f.match('position',{...row.options[0],polarity:'inverse'}).status,'selected');
});

const read=value=>({confirmed:true,state:{availability:'current',point:{value,quality:{validity:'good',freshness:'fresh'}}}});
test('contact polarity requires explicit consent and drives single and double point display semantics',()=>{
  for (const [type,kind,positive,negative] of [['single_point','singlePoint',true,false],['double_point','doublePoint','on','off']]) {
    const f=fixture();
    const point=f.slot('position','分合位置','',type);
    const row=f.match('position');
    assert.equal(row.status,'choose');
    assert(row.autoPolarity);
    const selected=row.options[0];
    assert(!f.match('position',selected).autoPolarity);
    assert(!f.match('position',{...selected,polarity:'guess'}).assignment);
    for (const polarity of ['normal','inverse']) {
      const {binding}=f.match('position',{...selected,polarity}).assignment;
      assert.equal(discreteMeaning(binding,read({kind,value:positive})),polarity==='normal'?'closed':'open');
      assert.equal(discreteMeaning(binding,read({kind,value:negative})),polarity==='normal'?'open':'closed');
      if (kind==='doublePoint') {
        assert.equal(discreteMeaning(binding,read({kind,value:'intermediate'})),'intermediate');
        assert.equal(discreteMeaning(binding,read({kind,value:'indeterminate'})),'invalid');
      }
    }
    point.nodes.push('beta');
    assert(!f.match('position').autoPolarity);
  }
});

test('enumerated states use explicit distinct literal codes and never infer open from an unmatched code',()=>{
  const f=fixture();
  f.slot('S1','开关位置','','enumeration');
  const row=f.match('position');
  assert(!row.autoPolarity);
  const choice=row.options[0];
  for (const open of ['',undefined,'1','  ','x\n','a'.repeat(129)]) {
    assert(!f.match('position',{...choice,open,closed:'1',polarity:'normal'}).assignment);
  }
  const {binding}=f.match('position',{...choice,open:'01',closed:'1'}).assignment;
  for (const [code,expected] of [['01','open'],['1','closed'],['0','unknown']])
    assert.equal(discreteMeaning(binding,read({kind:'enumeration',code})),expected);
});

test('existing manual values and selected sources are preserved, slot drift and duplicates block matching',()=>{
  const f=fixture();
  f.slot('slot-1','电流','A','analog',['one','two']);
  f.slot('slot-2','有功','kW');
  const {binding}=f.match('current',f.match('current').options[1]).assignment;
  const value={...createElement('value'),equipmentId,binding};
  f.scene.elements.push(value);
  const kept=f.match('current',f.match('current').options[0]);
  assert.equal(kept.status,'kept');
  assert.equal(kept.matchedOption.nodeId,'two');
  assert(!kept.assignment);
  value.groupId='std-current-display1';
  value.bindingSlot={key:'slot-1',label:'电流',unit:'A',decimals:2,property:'value'};
  assert.deepEqual(validateScene(f.scene),[]);
  assert.equal(f.match('current').status,'kept');
  const overwritten=structuredClone(value);
  value.binding=f.match('power').assignment.binding;
  assert.equal(f.match('current').status,'conflict');
  assert(!f.match('current').assignment);
  Object.assign(value,overwritten);
  value.bindingSlot.key='slot-2';
  assert.equal(f.match('current').status,'conflict');
  Object.assign(value,overwritten);
  f.scene.elements.push({...value,id:'duplicate'});
  assert.equal(f.match('current').status,'conflict');
});

test('existing contact mappings must distinguish polarity and resolve to an authorized source',()=>{
  const f=fixture();
  const p=f.slot('pos','开关状态','','single_point');
  f.breaker.binding=f.match('position',{...f.match('position').options[0],polarity:'inverse'}).assignment.binding;
  const original=structuredClone(f.breaker);
  assert.equal(f.match('position').status,'kept');
  p.nodes=['other'];
  assert.equal(f.match('position').status,'conflict');
  p.nodes=['alpha'];
  assert.deepEqual(f.breaker,original);
  f.breaker.binding.states=[];
  assert.equal(f.match('position').status,'conflict');
  f.breaker.binding.states=[{value:'1',meaning:'open'},{value:'true',meaning:'closed'}];
  assert.equal(f.match('position').status,'conflict');
});

test('a pinned project role resolves its stable instance slot even after renaming',()=>{
  const f=fixture();
  f.slot('instance','自定义名称','A');
  f.device.projectTemplate={templateId:'template',versionId:'v1',slots:[{definitionId:'signal',slotId:'instance'}]};
  const definition={roles:[{roleId:'current',slotId:'signal'}],slots:[{...f.device.slots[0],slotId:'signal'}],suggestions:[]};
  f.directory.projectTemplates={versions:[{templateId:'template',versionId:'v1',definition}]};
  assert.equal(f.match('current').assignment.slotId,'instance');
  definition.roles[0].roleId='unrelated';
  f.device.slots[0].name='电流';
  assert.equal(f.match('current').status,'missing');
});

test('shared contacts cannot assign opposite polarity across selected and unselected switches',()=>{
  const f=fixture();
  f.slot('position','位置','','single_point');
  const other=structuredClone(f.device);
  Object.assign(other,{equipmentId:'qf102',code:'QF102'});
  other.pointBindings[0].bindingId='unique';
  f.directory.equipment.push(other);
  const second={...f.breaker,id:'second',equipmentId:other.equipmentId};
  f.scene.elements.push(second);
  const requests=[f.device,other].map(d=>({equipmentId:d.equipmentId,key:d.equipmentId,role:'position'}));
  const option=f.match('position').options[0];
  const choices=new Map([[equipmentId,{...option,polarity:'normal'}],[other.equipmentId,{...option,polarity:'inverse'}]]);
  const run=()=>matchStandardPoints({...f,stationId,requests,choices});
  const bad=run();
  assert(bad.every(r=>r.status==='conflict' && !r.assignment));
  choices.get(other.equipmentId).polarity='normal';
  const good=run();
  assert(good.every(r=>r.status==='selected'));
  second.binding=good[1].assignment.binding;
  second.binding.states[0].value='false';
  second.binding.states[1].value='true';
  assert.equal(f.match('position',{...option,polarity:'normal'}).status,'selected');
  assert.equal(f.match('position',{...option,polarity:'inverse'}).status,'conflict');
  second.binding.states=[];
  assert.equal(f.match('position',{...option,polarity:'normal'}).status,'conflict');
});

test('cleared displays and orphan labels cannot create duplicate measurements on regeneration',()=>{
  const f=fixture();
  f.slot('current','电流','A');
  const el={...createElement('text'),equipmentId,groupId:'std-current-row',text:'I'};
  f.scene.elements.push(el);
  assert.equal(f.match('current').status,'conflict');
  f.scene.elements.push({...createElement('value'),equipmentId,groupId:el.groupId,
    bindingSlot:{key:'current',label:'电流',unit:'A',property:'value',decimals:2}});
  const result=f.match('current');
  assert.equal(result.status,'conflict');
  assert(!result.assignment);
});
