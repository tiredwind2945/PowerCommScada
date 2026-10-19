import test from 'node:test';
import assert from 'node:assert/strict';
import {createMonitoring} from '../features/auxiliary/monitoring.mjs';
import {monitoringDirectoryChecks} from '../features/auxiliary/monitoring-checks.mjs';
import {readEquipmentCheckCatalog} from '../features/equipment/catalog-check.mjs';
import {defaultClientSettings} from '@powercomm/channel-ui/model';

function fixture(){
  const device={equipmentId:'detector',stationId:'s',areaId:'',name:'同名设备',category:'general',configurationStatus:'pending',slots:[{slotId:'slot',name:'任意改名',allowedPointTypes:['single_point'],unit:'',required:false}],pointBindings:[{bindingId:'equipment-binding',slotId:'slot',pointId:'p'}],auxiliaryMonitoring:{...createMonitoring('fireDevice'),controllerEquipmentId:'controller',zoneAreaId:'zone',circuit:'L',signals:[{role:'fire',slotId:'slot',activeValue:false}]}};
  const controller={...structuredClone(device),equipmentId:'controller',configurationStatus:'ready',auxiliaryMonitoring:{...createMonitoring('fireController'),signals:[{role:'fire',slotId:'slot',activeValue:true}]}};
  const directory={projectId:'project',stations:[{stationId:'s',name:'站'}],areas:[{areaId:'zone',stationId:'s'}],equipment:[controller,device]};
  const points=[{id:'p',name:'原始信号',type:'single_point',unit:'',inputs:[{bindingId:'input',channelId:'c',ioa:100,typeId:1,enabled:true}]}];
  const channels=[{id:'c',nodeId:'n',protocol:'iec104',roleLabel:'采集',enabled:true,settings:{...defaultClientSettings(),remoteAddress:'127.0.0.1'}}];
  const options={points,channels,pointsComplete:true,channelsComplete:true};
  return {device,controller,directory,points,channels,options,report:()=>monitoringDirectoryChecks(directory,options).find(r=>r.device.equipmentId==='detector')};
}
test('specialized role report follows stable IDs, confirmed false polarity and the unique source',()=>{
  const f=fixture(),before=structuredClone(f.directory),report=f.report(),role=report.roles[0];
  assert.equal(report.status,'checked');assert.equal(role.activeValue,false);assert.equal(role.source.nodeId,'n');assert.equal(role.source.bindingId,'input');assert.equal(role.source.ioa,100);assert.equal(role.pointId,'p');
  assert.equal(report.roles.find(r=>r.id==='fault').status,'optional');assert.deepEqual(f.directory,before);
  f.device.name='同名替换';f.device.slots[0].name='在线状态';assert.equal(f.report().roles[0].id,'fire');assert.equal(f.report().status,'checked');
});
test('unread and absent points/channels are distinct, and partial scans never prove absence',()=>{
  const f=fixture();f.options.points=[];f.options.pointsComplete=false;assert.equal(f.report().roles[0].status,'unverified');
  f.options.pointsComplete=true;assert.equal(f.report().roles[0].status,'missing');
  f.options.points=f.points;f.options.channels=[];f.options.channelsComplete=false;assert.equal(f.report().roles[0].status,'unverified');
  f.options.channelsComplete=true;assert.equal(f.report().roles[0].status,'missing');
});
test('required roles, duplicate slots, type/unit mismatch and unconfirmed polarity surface independently',()=>{
  for(const change of [f=>f.device.auxiliaryMonitoring.signals=[],f=>delete f.device.auxiliaryMonitoring.signals[0].activeValue,f=>f.device.pointBindings=[],f=>f.points[0].type='double_point',f=>f.points[0].unit='V',f=>f.device.slots[0].unit='V',f=>f.device.auxiliaryMonitoring.signals.push({role:'fault',slotId:'slot',activeValue:true})]){
    const f=fixture();change(f);assert.equal(f.report().status,'missing');
  }
  const f=fixture();delete f.device.auxiliaryMonitoring.signals[0].activeValue;f.points[0].type='analog';assert.deepEqual(f.report().roles[0].findings.map(i=>i.code),['polarity','pointType']);
});
test('no IEC104 source is explicitly unverified and multiple enabled sources are a conflict',()=>{
  const f=fixture();f.points[0].inputs=[];assert.equal(f.report().status,'unverified');
  f.points[0].inputs=[{...fixture().points[0].inputs[0],enabled:false}];assert.equal(f.report().status,'unverified');
  f.points[0].inputs=[fixture().points[0].inputs[0],{...fixture().points[0].inputs[0],bindingId:'other'}];assert.equal(f.report().status,'missing');
});
test('source channel must have an enabled acquisition role, node assignment and valid parameters',()=>{
  for(const change of [{enabled:false},{roleLabel:'转发'},{nodeId:'unassigned'},{settings:null},{settings:{}}]){const f=fixture();Object.assign(f.channels[0],change);assert.equal(f.report().status,'missing');}
  const f=fixture();f.channels[0].protocol='iec61850';assert.equal(f.report().status,'unverified');assert.match(f.report().roles[0].findings[0].message,/其他协议待核验/);
});
test('fire topology, security zones, related type/station and module exclusions are checked',()=>{
  for(const change of [f=>f.device.auxiliaryMonitoring.controllerEquipmentId='',f=>f.controller.stationId='other',f=>f.device.auxiliaryMonitoring.circuit='',f=>f.directory.areas=[],f=>f.device.auxiliaryMonitoring.relatedEquipmentIds=['controller'],f=>f.device.auxiliaryMonitoring.relatedEquipmentIds=['missing']]){const f=fixture();change(f);assert.equal(f.report().status,'missing');}
  const f=fixture();f.directory.auxiliaryPresentation={enabledModules:[]};assert.equal(f.report().status,'attention');
  f.controller.configurationStatus='pending';assert.ok(f.report().issues.some(i=>i.code==='controllerPending'));
  f.device.auxiliaryMonitoring={...createMonitoring('access'),signals:[{role:'open',slotId:'slot',activeValue:false}]};assert.ok(f.report().issues.some(i=>i.code==='zone'));
});
test('all-optional professional profiles still need a configured signal; no thresholds or identities are invented',()=>{
  const f=fixture();f.device.auxiliaryMonitoring=createMonitoring('transformer');assert.equal(f.report().status,'missing');
  f.device.auxiliaryMonitoring.signals=[{role:'oilTemperature',slotId:'slot'}];Object.assign(f.device.slots[0],{allowedPointTypes:['analog'],unit:'℃'});Object.assign(f.points[0],{type:'analog',unit:'℃'});
  assert.equal(f.report().status,'checked');assert.equal(f.report().roles[0].activeValue,undefined);assert.equal(f.report().roles[0].threshold,undefined);
});
function scanFixture(){
  const calls=[],signal=new AbortController(),version='9007199254740993';
  const f={calls,signal,pointPages:[{points:[{id:'p1'}],nextAfterPointId:'p1'},{points:[{id:'p2'}],nextAfterPointId:null}],channelPages:[{channels:[{id:'c1'}],nextAfterChannelId:null}],directory:{projectId:'project',revisionRowVersion:version,rowVersion:'7'}};
  const read=(kind,pages,cursor,requestSignal)=>{calls.push([kind,cursor]);assert.equal(requestSignal,signal.signal);const index=cursor?1:0;return {...pages[index],revisionRowVersion:version};};
  f.args={equipment:{points:async(cursor,s)=>read('points',f.pointPages,cursor,s),draft:async()=>{calls.push(['directory']);return f.directory;}},channels:{list:async(revision,cursor,s)=>{assert.equal(revision,'draft');return read('channels',f.channelPages,cursor,s);}},revisionId:'draft',revisionRowVersion:version,directoryRowVersion:'7',signal:signal.signal};
  return f;
}
test('complete check reauthorizes all three resources after scanning and preserves uint64 versions',async()=>{
  const f=scanFixture(),result=await readEquipmentCheckCatalog(f.args);
  assert.deepEqual(result.points.map(p=>p.id),['p1','p2']);assert.equal(result.revisionRowVersion,'9007199254740993');assert.equal(result.revisionId,'draft');assert.equal(result.projectId,'project');
  assert.deepEqual(f.calls,[['points',''],['points','p1'],['channels',''],['points',''],['channels',''],['directory']]);
});
test('point/channel/directory version changes fail the whole scan, including final reread',async()=>{
  for(const kind of ['points','channels','directory']){
    const f=scanFixture();if(kind==='directory')f.directory.rowVersion='8';else{const original=kind==='points'?f.args.equipment.points:f.args.channels.list;let count=0;const change=async(...a)=>{const body=await original(...a);if(++count===(kind==='points'?3:2))body.revisionRowVersion='9007199254740994';return body;};if(kind==='points')f.args.equipment.points=change;else f.args.channels.list=change;}
    await assert.rejects(readEquipmentCheckCatalog(f.args),{status:409});
  }
});
test('read denial during final authorization reread exposes no partial evidence',async()=>{
  const f=scanFixture(),original=f.args.channels.list;let count=0;
  f.args.channels.list=async(...a)=>{if(++count===2){const error=Error('撤权');error.status=403;throw error;}return original(...a);};
  await assert.rejects(readEquipmentCheckCatalog(f.args),{status:403});assert.equal(f.calls.some(c=>c[0]==='directory'),false);
});
test('cancelled scans stop before accepting a late successful response',async()=>{
  const f=scanFixture(),original=f.args.equipment.points;f.args.equipment.points=async(...a)=>{const body=await original(...a);f.signal.abort();return body;};
  await assert.rejects(readEquipmentCheckCatalog(f.args),{name:'AbortError'});assert.equal(f.calls.length,1);
});
test('oversized pages, cursor repeats, empty advancing pages and duplicate IDs fail closed',async()=>{
  for(const page of [{points:Array.from({length:51},(_,i)=>({id:`p${String(i).padStart(2,'0')}`})),nextAfterPointId:null},{points:[],nextAfterPointId:'p'},{points:[{id:'p1'},{id:'p1'}],nextAfterPointId:null},{points:[{id:'p1'}],nextAfterPointId:'other'}]){
    const f=scanFixture();f.pointPages=[page];await assert.rejects(readEquipmentCheckCatalog(f.args),/分页|页大小/);
  }
});
test('exactly 2000 catalog rows can pass but an unfinished 40-page scan cannot be called complete',async()=>{
  for(const overflow of [false,true]){
    const f=scanFixture();f.args.equipment.points=async(cursor)=>{const start=cursor?Number(cursor.slice(1))+1:0,points=Array.from({length:50},(_,i)=>({id:`p${String(start+i).padStart(4,'0')}`}));return {points,nextAfterPointId:start===1950&&!overflow?null:points.at(-1).id,revisionRowVersion:f.args.revisionRowVersion};};
    if(overflow)await assert.rejects(readEquipmentCheckCatalog(f.args),/2,000/);else assert.equal((await readEquipmentCheckCatalog(f.args)).points.length,2000);
  }
});
