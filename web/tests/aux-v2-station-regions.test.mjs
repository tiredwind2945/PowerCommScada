import test from 'node:test';
import assert from 'node:assert/strict';
import {DEVICES,ALARMS} from '../dev/prototypes/aux-control-review-v2/demo-data.mjs';
import {buildStationRegions,summarizeStationRegion} from '../dev/prototypes/aux-control-review-v2/station-regions.mjs';
import {renderRegionStatus} from '../dev/prototypes/aux-control-review-v2/station-regions-view.mjs';
import {expandControlDemoDevices} from '../dev/prototypes/aux-control-review-v2/control-usability.mjs';
import {dataQuality} from '../dev/prototypes/aux-control-review-v2/measurement-presentation.mjs';

const fresh=()=>({devices:structuredClone(DEVICES),alarms:structuredClone(ALARMS)});
const esc=value=>String(value).replace(/[&<>"']/g,char=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[char]));

test('installation regions partition the directory without moving or duplicating devices',()=>{
 const {devices,alarms}=fresh(),before=JSON.stringify(devices),model=buildStationRegions(devices,alarms);
 assert.equal(model.building.total,76);
 assert.equal(model.rooms.reduce((sum,room)=>sum+room.total,0),76);
 assert.equal(new Set(model.rooms.flatMap(room=>room.devices.map(device=>device.id))).size,76);
 assert.equal(JSON.stringify(devices),before);
 assert.deepEqual(model.floors.map(floor=>floor.total),[54,22]);
});

test('a battery room includes environmental, fire, security and lighting devices and both alarms',()=>{
 const {devices,alarms}=fresh(),room=buildStationRegions(devices,alarms).byKey.get('1:蓄电池室');
 assert.equal(room.total,9);
 assert.deepEqual([...new Set(room.devices.map(device=>device.module))].sort(),['environment','fire','lighting','security']);
 assert.deepEqual(new Set(room.active.map(alarm=>alarm.device)),new Set(['f3','t2']));
 assert.equal(room.tone,'danger');
 assert.equal(room.peak.value,34.2);
 assert.equal(room.peak.excess,2.2);
 assert.equal(room.validSensors,4);
 assert.equal(room.metrics.find(metric=>metric.key==='smoke').value,'告警');
});

test('business severity and unknown data coexist through building, floor and room aggregation',()=>{
 const {devices,alarms}=fresh(),model=buildStationRegions(devices,alarms),room=model.byKey.get('1:通信室');
 assert.equal(room.tone,'warning');
 assert.equal(room.unknown.length,4);
 assert.equal(room.metrics.find(metric=>metric.key==='temperature').value,'—');
 assert.equal(room.metrics.find(metric=>metric.key==='smoke').tone,'warning');
 assert.equal(room.metrics.find(metric=>metric.key==='smoke').value,'故障');
 assert.equal(model.byKey.get('floor1').severity,'danger');
 assert.equal(model.byKey.get('floor1').unknown.length,4);
 assert.equal(model.building.severity,'danger');
 assert.equal(model.building.unknown.length,6);
});

test('loss of connection retains the last alarm severity and hides every current reading',()=>{
 const {devices,alarms}=fresh();
 const model=buildStationRegions(devices,alarms,{statusOf:()=> 'offline',qualityOf:device=>dataQuality(device,true)});
 assert.equal(model.building.severity,'danger');
 assert.equal(model.building.unknown.length,76);
 assert.equal(model.building.lastAlarm,true);
 assert.equal(model.building.sourceTime,'待同步');
 const battery=model.byKey.get('1:蓄电池室');
 assert.equal(battery.metrics.find(metric=>metric.key==='temperature').value,'—');
 assert.equal(battery.metrics.find(metric=>metric.key==='humidity').value,'—');
 assert.equal(battery.metrics.find(metric=>metric.key==='smoke').value,'末次告警');
 assert.equal(battery.metrics.find(metric=>metric.key==='water').value,'待同步');
 assert.equal(battery.validSensors,0);
 assert.equal(model.byKey.get('transformers').metrics.every(metric=>metric.value==='—'),true);
 const status=renderRegionStatus(battery,{esc});
 assert.match(status,/末次严重告警/);
 assert.match(status,/9未知/);
});

test('acknowledging an active fire alarm does not remove it or downgrade the region',()=>{
 const {devices,alarms}=fresh();alarms.find(alarm=>alarm.id==='a1').ack=true;
 const room=buildStationRegions(devices,alarms).byKey.get('1:蓄电池室');
 assert.equal(room.tone,'danger');
 assert.equal(room.active.length,2);
 assert.equal(room.pending.length,1);
 assert.equal(room.records.some(alarm=>alarm.id==='a1'&&alarm.ack),true);
});

test('recovered but unacknowledged records remain pending without an active red alarm',()=>{
 const device={id:'sensor',floor:1,room:'控制室',type:'smoke',status:'normal',quality:'good',value:'正常'};
 const alarm={id:'alarm',device:'sensor',state:'recovered',ack:false,severity:'danger'};
 const region=summarizeStationRegion({key:'room'},[device],[alarm]);
 assert.equal(region.active.length,0);
 assert.equal(region.pending.length,1);
 assert.equal(region.recoveredPending.length,1);
 assert.equal(region.severity,null);
 assert.equal(region.tone,'pending');
});

test('a bad high reading is excluded from environmental peaks while its alarm is retained',()=>{
 const {devices,alarms}=fresh();devices.find(device=>device.id==='t2').quality='bad';
 const room=buildStationRegions(devices,alarms).byKey.get('1:蓄电池室');
 assert.equal(room.peak.value,29.9);
 assert.equal(room.validSensors,3);
 assert.equal(room.unknown.length,1);
 assert.equal(room.severity,'danger');
 assert.equal(room.records.some(alarm=>alarm.device==='t2'),true);
});

test('unbound scene zones never imply normal measurements or a zero concentration',()=>{
 const {devices,alarms}=fresh(),model=buildStationRegions(devices,alarms);
 for(const key of ['yard','annex','entrance','perimeter']){
  const region=model.byKey.get(key);
  assert.equal(region.tone,'unbound');assert.equal(region.metrics.length,0);assert.equal(region.total,0);
 }
 const object=model.byKey.get('transformers');
 assert.deepEqual(object.devices.map(device=>device.id).sort(),['oil1','pd1']);
 assert.equal(object.devices.every(device=>device.floor===1&&device.room==='控制室'),true);
 assert.match(renderRegionStatus(object,{esc}),/量测有效/);
 assert.equal(object.metrics.some(metric=>metric.key==='temperature'),false);
 assert.equal(model.building.total,76);
});

test('gas readings require an explicit binding and missing values do not turn into zero',()=>{
 const {devices,alarms}=fresh(),model=buildStationRegions(devices,alarms);
 const room=model.byKey.get('1:继保室');
 assert.equal(room.metrics.find(metric=>metric.key==='sf6').value,'320');
 assert.match(room.metrics.find(metric=>metric.key==='sf6').detail,/GIS室/);
 assert.equal(model.building.metrics.some(metric=>metric.label==='氧气浓度'),false);
 const oxygen={id:'oxygen',environmentMetric:'oxygen',type:'quantity',floor:1,room:'控制室',status:'normal',quality:'good',value:null,unit:'%'};
 const region=summarizeStationRegion({key:'oxygen-room'},[oxygen],[]);
 assert.equal(region.metrics[0].value,'—');
 assert.equal(region.metrics[0].unit,'');
 assert.equal(summarizeStationRegion({key:'no-binding'},[{...oxygen,environmentMetric:undefined,name:'氧气浓度'}],[]).metrics.length,0);
});

test('an unmapped room remains in the directory and is never assigned a guessed floor position',()=>{
 const {devices,alarms}=fresh(),model=buildStationRegions(devices,alarms),guard=model.byKey.get('1:保安室');
 assert.equal(guard.total,1);assert.equal(guard.position,null);
 assert.equal(guard.unplaced.length,1);
 assert.equal(model.building.unplaced.length,1);
 const dense=buildStationRegions(expandControlDemoDevices(devices),alarms);
 assert.equal(dense.building.total,107);
 assert.equal(dense.rooms.reduce((sum,room)=>sum+room.total,0),107);
 assert.equal(new Set(dense.rooms.flatMap(room=>room.devices.map(device=>device.id))).size,107);
 assert.equal(dense.building.unplaced.length,32);
});

test('disabled modules and another station cannot leak devices or alarms into a region',()=>{
 const {devices,alarms}=fresh();
 const withoutFire=buildStationRegions(devices.filter(device=>device.module!=='fire'),alarms).byKey.get('1:蓄电池室');
 assert.equal(withoutFire.total,8);assert.equal(withoutFire.severity,'warning');
 assert.equal(withoutFire.records.some(alarm=>alarm.device==='f3'),false);
 const south=buildStationRegions(devices.filter(device=>['t1','t3','ac1','w1','p1','level1'].includes(device.id)),alarms);
 assert.equal(south.building.total,6);
 assert.equal(south.byKey.has('1:蓄电池室'),false);
 assert.equal(south.byKey.get('transformers').tone,'unbound');
 assert.equal(south.building.records.some(alarm=>alarm.device==='f3'),false);
});

test('source times never fall back to receipt time',()=>{
 const device={id:'t',floor:1,room:'控制室',type:'sensor',status:'normal',quality:'good',temperature:25,humidity:50,sourceTime:null,receivedTime:'2026-10-14T09:42:18+08:00'};
 assert.equal(summarizeStationRegion({key:'room'},[device],[]).sourceTime,'待同步');
});


test('a valid severe device signal cannot be masked by a lower-severity alarm or shown as untriggered',()=>{
 const devices=[{id:'smoke',floor:1,room:'控制室',type:'smoke',quality:'good',status:'danger',value:'烟雾触发'},{id:'temperature',floor:1,room:'控制室',type:'sensor',quality:'good',status:'warning',temperature:34,humidity:50}];
 const alarms=[{id:'temperature-alarm',device:'temperature',state:'active',ack:false,severity:'warning',title:'温度超限'}];
 const region=summarizeStationRegion({key:'room'},devices,alarms);
 assert.equal(region.severity,'danger');
 assert.equal(region.headline,'烟雾触发');
 assert.equal(region.metrics.find(metric=>metric.key==='smoke').value,'告警');
 assert.equal(region.metrics.find(metric=>metric.key==='smoke').tone,'danger');
});
