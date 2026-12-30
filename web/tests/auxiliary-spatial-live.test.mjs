import test from 'node:test';
import assert from 'node:assert/strict';
import {spatialProjection,stationDisplay,stationFloorStatus} from '../features/auxiliary/spatial/live.mjs';
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
import {createDirectory,createEquipment,createStation} from '../features/equipment/model.mjs';
import {spatialBinding} from '../features/equipment/auxiliary-spatial.mjs';

function fixture(){
  const directory=createDirectory('test');
  directory.stations=[{...createStation(),stationId:'north'},{...createStation(),stationId:'south'}];
  const device={...createEquipment('north'),name:'水位监测',equipmentId:'level',code:'L',category:'water',
    slots:[{slotId:'l',name:'水位',unit:'mm',required:true,allowedPointTypes:['analog']}],
    pointBindings:[{bindingId:'b',slotId:'l',pointId:'p'}]};
  device.auxiliarySpatial=spatialBinding(device,'level_transmitter');
  directory.equipment=[device];
  const point={pointId:'p',canReadRealtime:true,sourceStatus:'active',sources:[{nodeId:'a',enabled:true}]};
  const reading={confirmed:true,state:{availability:'current',point:{value:{kind:'float64',value:358},
    quality:{validity:'good',freshness:'fresh'}}}};
  const alarm={rule:{ruleId:'hi',kind:'analogHigh',pointId:'p',severity:'major'},enabled:true,
    state:{active:true,synchronized:true,acknowledged:false,occurrenceId:'current'}};
  const input={directory,points:[point],readings:{'["a","p"]':reading},alarms:[]};
  const context={stationId:'north',module:'water',equipmentIds:['level']};
  const view=()=>spatialProjection(projectAuxiliarySnapshot(input),context);
  return {view,context,input,device,alarm,point,reading};
}

test('spatial readings are current only within station, enabled module and visible device scope',()=>{
  const {view,input,context,point}=fixture();
  assert.equal(view().items[0].status,'358mm');
  assert.equal(view().aggregate,'normal');
  point.canReadRealtime=false;
  assert.equal(view().aggregate,'unknown');
  assert.doesNotMatch(view().items[0].status,/358/);
  context.stationId='south';
  assert.deepEqual(view().items,[]);
  context.stationId='north';
  context.equipmentIds=[];
  assert.deepEqual(view().items,[]);
  context.equipmentIds=['level'];
  input.preview=true;
  assert.deepEqual(view().items,[]);
  input.preview=false;
  input.directory.auxiliaryPresentation={enabledModules:[]};
  assert.deepEqual(view().items,[]);
});

test('an unavailable or uncertain alarm stream never implies an all-clear',()=>{
  const {view,input,alarm}=fixture();
  input.alarms=null;
  assert.equal(view().aggregate,'unknown');
  assert.match(view().items[0].status,/告警不可用/);
  input.alarms=[alarm];
  alarm.state.synchronized=false;
  assert.equal(view().aggregate,'unknown');
  assert.match(view().items[0].status,/待同步/);
  assert.doesNotMatch(view().items[0].status,/告警发生中/);
});

test('a current alarm remains visible with bad point quality and is distinct from recovery',()=>{
  const {view,input,alarm,reading}=fixture();
  input.alarms=[alarm];
  assert.equal(view().tones.level_transmitter,'danger');
  reading.state.point.quality.validity='bad';
  assert.equal(view().aggregate,'danger');
  assert.doesNotMatch(view().items[0].status,/358/);
  assert.match(view().items[0].status,/数据未知.*告警发生中/);
  alarm.state.active=false;
  assert.equal(view().aggregate,'unknown');
  assert.match(view().items[0].status,/已恢复未确认/);
  alarm.state.acknowledged=true;
  assert.deepEqual(view().records,[]);
});

test('version drift, conflicting owners, and unbound devices cannot light a model',()=>{
  const {device,input,view,context,alarm}=fixture();
  input.alarms=[alarm];
  device.auxiliarySpatial.sceneVersion='0.9.0';
  assert.equal(view().stale,1);
  assert.deepEqual(view().records,[]);
  assert.deepEqual(view().tones,{});
  device.auxiliarySpatial=spatialBinding(device,'water_meter');
  const copy={...device,equipmentId:'other',code:'Z'};
  input.directory.equipment.push(copy);
  context.equipmentIds.push(copy.equipmentId);
  assert.equal(view().stale,2);
  assert.deepEqual(view().items,[]);
  copy.auxiliarySpatial=spatialBinding(copy,'drain_pump');
  assert.equal(view().items.length,2);
  assert.equal(view().records.length,1);
  // Filtering out the owner of a shared alarm must not reassign it.
  context.equipmentIds=['other'];
  assert.deepEqual(view().records,[]);
  delete copy.auxiliarySpatial;
  assert.deepEqual(view().tones,{});
});

test('station summary counts shared alarms once and separates shared navigation from device identity',()=>{
  const {input,device,alarm,context,view}=fixture();
  function add(category,id){
    const item={...device,equipmentId:id,category,code:id,name:id};
    input.directory.equipment.push({...item,auxiliarySpatial:spatialBinding(item,id)});
    context.equipmentIds.push(id);
  }
  add('fire','smoke_detector');
  add('monitoring','transformer');
  add('environment','temperature_humidity');
  add('power','ups');
  context.module='overview';
  input.alarms=[alarm];
  const projection=view();
  assert.equal(projection.records.length,1);
  assert.equal(projection.items.length,5);
  assert.deepEqual(projection.tones,{});
  const {badges,tones}=stationDisplay(projection);
  assert.equal(badges.length,3);
  assert.equal(tones.transformerEast,tones.transformerWest);
  assert.equal(badges.filter(b=>b.status.includes('发生中')).length,1);
  assert.match(badges.find(b=>b.peer).name,/在线监测 .*消防 · 3 台/);
  context.module='monitoring';
  assert.deepEqual(Object.keys(view().tones).sort(),['transformer','ups']);
  assert.deepEqual(spatialProjection(projectAuxiliarySnapshot(input),context,'fire').items,[]);
  input.directory.auxiliaryPresentation={enabledModules:['power']};
  assert.deepEqual(view().items.map(item=>item.device.id),['ups']);
  context.module='overview';
  assert.deepEqual(stationDisplay(view()).badges.map(b=>b.name),['在线监测 · 1 台']);
});

test('an environmental sensor and smoke detector cannot light each other’s scene',()=>{
  const {input,device,alarm,context,view}=fixture();
  device.category='fire';
  device.auxiliarySpatial=spatialBinding(device,'smoke_detector');
  input.alarms=[alarm];
  context.module='environment';
  assert.deepEqual(view().items,[]);
  context.module='fire';
  assert.deepEqual(view().tones,{smoke_detector:'danger'});
  context.equipmentIds=[];
  assert.deepEqual(view().records,[]);
  context.equipmentIds=[device.equipmentId];
  device.auxiliarySpatial.modelSha256='0'.repeat(64);
  assert.deepEqual(view().tones,{});
  assert.equal(view().stale,1);
});

test('control building floor counts active records once and keeps unknown and recovered states distinct',()=>{
  const {input,context,alarm}=fixture();
  const entries=[{screenId:'f',equipmentIds:['level','level']}];
  const status=()=>stationFloorStatus(projectAuxiliarySnapshot(input),context,entries).get('f');
  assert.deepEqual(status(),{tone:'normal',text:'正常'});
  input.alarms=[alarm];
  assert.deepEqual(status(),{tone:'danger',text:'1 条告警'});
  alarm.state.synchronized=false;
  assert.deepEqual(status(),{tone:'unknown',text:'待同步'});
  alarm.state.synchronized=true;
  alarm.state.active=false;
  assert.deepEqual(status(),{tone:'warning',text:'恢复待确认'});
  input.alarms=null;
  assert.deepEqual(status(),{tone:'unknown',text:'待同步'});
  context.equipmentIds=[];
  assert.deepEqual(status(),{tone:'unknown',text:'无可见设备'});
});

test('shared alarm ownership does not migrate when the visible equipment layer changes',()=>{
  const {input,context}=fixture();
  const snapshot=projectAuxiliarySnapshot(input);
  snapshot.devices.push({...snapshot.devices[0],id:'peer'});
  snapshot.alarms=[{equipmentIds:['level','peer'],state:'active'}];
  const entries=['level','peer'].map(id=>({screenId:id,equipmentIds:[id]}));
  context.equipmentIds=['peer'];
  const states=stationFloorStatus(snapshot,context,entries);
  assert.equal(states.get('level').text,'无可见设备');
  assert.equal(states.get('peer').text,'正常');
});

test('自动场景使用同站可见设备的发布 ID 读取量测和告警，保留手工关联和待复核状态',()=>{
  const {device,input,context,alarm,point}=fixture();
  const automatic=()=>spatialProjection(projectAuxiliarySnapshot(input),context,context.module,{automatic:true});
  input.alarms=[alarm];
  assert.equal(automatic().items[0].instanceId,'level_transmitter');
  device.auxiliarySpatial.sceneVersion='0.9.0';
  assert.equal(automatic().stale,1);
  assert.deepEqual(automatic().items,[]);
  delete device.auxiliarySpatial;
  const copy={...device,equipmentId:'other',code:'other',pointBindings:[]};
  input.directory.equipment.push(copy,{...copy,stationId:'south',equipmentId:'foreign',code:'foreign'});
  context.equipmentIds.push('other','foreign');
  const result=automatic();
  assert.deepEqual(result.items.map(i=>i.instanceId).sort(),['device:level','device:other']);
  const linked=result.items.find(i=>i.device.id==='level');
  assert.equal(linked.model,'level');
  assert.match(linked.status,/358mm.*告警发生中/);
  assert.equal(result.records.length,1);
  assert.doesNotMatch(result.items.find(i=>i.device.id==='other').status,/358mm|告警发生中/);
  point.canReadRealtime=false;
  assert.doesNotMatch(automatic().items.find(i=>i.device.id==='level').status,/358mm/);
  context.equipmentIds=['other'];
  assert.deepEqual(automatic().records,[]);
  input.preview=true;
  assert.deepEqual(automatic().items,[]);
  input.preview=false;
  input.directory.auxiliaryPresentation={enabledModules:[]};
  assert.deepEqual(automatic().items,[]);
});
