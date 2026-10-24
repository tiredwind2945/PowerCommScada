import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {catalog,pointCsv,monitoringManifest,mergeGeneratedPoint} from '../../tests/tools/specialized-monitoring/catalog.mjs';
import {validateTrial,publishedFixture,requireInitialHistorySeed} from '../../tests/tools/specialized-monitoring/session.mjs';
import {monitoringProfile} from '../features/auxiliary/monitoring.mjs';
import {previewMonitoringImport,applyMonitoringImport} from '../features/auxiliary/monitoring-import.mjs';
import {validateDirectory} from '../features/equipment/model.mjs';

function generated(){
  const fixture=catalog(),points=fixture.points.map((p,index)=>({...p,pointId:'point-'+index}));
  const directory={schemaVersion:1,projectId:fixture.projectId,stations:[{stationId:'station',name:'模拟站',code:'SPEC',description:''}],areas:fixture.zones.map((zone,index)=>({...zone,stationId:'station',parentAreaId:'',type:'general',description:'模拟',sortOrder:index})),equipment:fixture.devices.map(source=>{
    const devicePoints=points.filter(p=>p.deviceId===source.id),equipmentId='equipment-'+source.id;
    return {equipmentId,stationId:'station',areaId:source.zoneAreaId||'',name:source.name,category:source.module,code:devicePoints[0].channelId+':'+source.id,description:'明确模拟输入',configurationStatus:'pending',attributeDefinitions:[],attributeValues:[],slots:devicePoints.map((p,index)=>({slotId:source.id+'-slot-'+index,name:p.label,allowedPointTypes:[p.type],unit:p.unit,required:false})),pointBindings:devicePoints.map((p,index)=>({bindingId:source.id+'-binding-'+index,slotId:source.id+'-slot-'+index,pointId:p.pointId}))};
  }),auxiliaryPresentation:{schemaVersion:1,enabledModules:['security','monitoring','power']}};
  return {fixture,directory,points,evidence:{projectId:fixture.projectId,points:points.map(p=>({id:p.pointId,type:p.type,unit:p.unit})),channels:[]}};
}
test('read-only fixture freezes nine devices, three channels and nineteen points of each IEC104 type',()=>{
  const c=catalog();assert.equal(c.schemaVersion,1);assert.equal(c.scenarioProfile,'specialized-monitoring');assert.equal(c.purpose,'simulation');assert.equal(c.readOnly,true);assert.equal(c.nodeId,'specialized-monitor-node');
  assert.deepEqual(c.channels.map(c=>c.channelId),['spec-security','spec-monitoring','spec-power']);
  assert.deepEqual(c.devices.map(d=>c.points.filter(p=>p.deviceId===d.id).length),[4,5,5,4,3,2,6,3,6]);
  assert.equal(c.points.filter(p=>p.type==='single_point'&&p.typeId===30).length,19);assert.equal(c.points.filter(p=>p.type==='analog'&&p.typeId===36).length,19);
  assert.equal(new Set(c.points.map(p=>p.sourcePointId)).size,38);assert.equal(new Set(c.points.map(p=>[p.channelId,p.ioa].join(':'))).size,38);
});
test('role type, exact units, polarity and nullable change-only history match the production dictionary',()=>{
  for(const p of catalog().points){
    const role=monitoringProfile(p.profileId).roles.find(r=>r.id===p.propertyCode);assert.ok(role);assert.ok(role.types.includes(p.type));assert.ok(role.units.includes(p.unit));
    assert.notEqual(p.value,p.alternateValue);assert.deepEqual(p.historyPolicy,{schemaVersion:1,onValueChange:true,onQualityChange:true,periodicMillis:null,maximumGapMillis:null,floatDeadband:0,inputSource:p.type==='single_point'?'events':'realtime'});
    if(p.type==='single_point'){assert.equal(typeof p.activeValue,'boolean');assert.equal(typeof p.value,'boolean');}else{assert.equal(Object.hasOwn(p,'activeValue'),false);assert.ok(Number.isFinite(p.alternateValue));}
  }
  assert.deepEqual(catalog().points.filter(p=>p.activeValue===false).map(p=>p.sourcePointId),['intrusion.fault','access.tamper','dcPower.acLoss']);
});
test('actual generated point merge preserves frozen nonempty history over the generator null default',()=>{
  for(const source of catalog().points){
    const generated={pointId:'generated-point',rowVersion:'7',name:source.name,type:source.type,unit:source.unit,iec104Inputs:[{bindingId:'generated-binding',channelId:source.channelId,ioa:source.ioa}],historyPolicy:null};
    const merged=mergeGeneratedPoint(source,generated);assert.deepEqual(merged.historyPolicy,source.historyPolicy);assert.equal(merged.pointId,generated.pointId);assert.equal(merged.rowVersion,'7');assert.notEqual(merged.historyPolicy,source.historyPolicy);assert.equal(generated.historyPolicy,null);
    assert.throws(()=>mergeGeneratedPoint({...source,historyPolicy:null},generated));assert.throws(()=>mergeGeneratedPoint(source,{...generated,type:'counter'}));
  }
});
test('fifteen abnormal boolean rules and two explicit simulation thresholds exclude independent status feedback',()=>{
  const points=catalog().points,alarms=points.filter(p=>p.alarm);assert.equal(alarms.length,17);assert.equal(alarms.filter(p=>p.type==='single_point').length,15);
  for(const p of alarms){if(p.type==='single_point'){assert.equal(p.alarm.kind,'booleanEquals');assert.notEqual(p.value,p.activeValue);}else assert.ok(p.alarm.kind==='analogHigh'?p.value<p.alarm.threshold&&p.alternateValue>p.alarm.threshold:p.value>p.alarm.threshold&&p.alternateValue<p.alarm.threshold);}
  for(const id of ['intrusion.armed','access.open','access.locked','ups.bypass'])assert.equal(points.find(p=>p.sourcePointId===id).alarm,undefined);
  assert.equal(points.find(p=>p.sourcePointId==='transformer.oilTemperature').alarm.threshold,80);assert.equal(points.find(p=>p.sourcePointId==='dcPower.voltage').alarm.threshold,198);
  assert.equal(points.some(p=>['dischargeCount','operationCount'].includes(p.propertyCode)),false);
});
test('generated identities resolve through existing monitoring import into local pending and ready directory without rebinding',()=>{
  const f=generated(),manifest=monitoringManifest(f.directory,f.points),before=structuredClone(f.directory);
  const candidate=previewMonitoringImport(JSON.stringify(manifest),f.directory,f.evidence),pending=applyMonitoringImport(candidate,f.directory,f.evidence);
  assert.deepEqual(f.directory,before);assert.equal(pending.equipment.length,9);assert.ok(pending.equipment.every(e=>e.configurationStatus==='pending'));
  for(const [index,device] of pending.equipment.entries()){assert.deepEqual(device.slots,before.equipment[index].slots);assert.deepEqual(device.pointBindings,before.equipment[index].pointBindings);device.configurationStatus='ready';}
  assert.deepEqual(validateDirectory(pending),[]);assert.equal(pending.equipment.flatMap(e=>e.auxiliaryMonitoring.signals).length,38);
  assert.equal(pending.equipment.find(e=>e.auxiliaryMonitoring.profileId==='arrester').auxiliaryMonitoring.signals.some(s=>s.role==='dischargeCount'),false);
  assert.throws(()=>monitoringManifest(f.directory,f.points.map((p,index)=>index? p:{...p,pointId:'wrong-point'})),/Generated slot missing/);
});
test('each source CSV preserves protocol types and original simulation addresses without introducing commands',()=>{
  const c=catalog();for(const channel of c.channels){const points=c.points.filter(p=>p.channelId===channel.channelId),csv=pointCsv(points);assert.equal(csv.trim().split('\n').length,points.length+1);assert.match(csv,/sourcePointId,name,type,ioa,typeId,unit,equipmentCode,equipmentName,category,propertyCode/);assert.doesNotMatch(csv,/C_SC|C_DC|command|controlTarget/);}
});
test('trial session rejects enabled, missing or unknown control switches, external origins and invalid channel resources',()=>{
  const c=catalog(),manifest={...c,origin:'http://127.0.0.1:36000',channels:c.channels.map((channel,index)=>({...channel,port:37000+index}))},config={http:{listenAddress:'127.0.0.1',port:36000},control:{enabled:false,protocolEnabled:false,automaticProtocolEnabled:false,protocolReleaseEnabled:false}};
  assert.equal(validateTrial(manifest,config).origin,manifest.origin);
  for(const key of Object.keys(config.control)){const enabled=structuredClone(config);enabled.control[key]=true;assert.throws(()=>validateTrial(manifest,enabled));const missing=structuredClone(config);delete missing.control[key];assert.throws(()=>validateTrial(manifest,missing));}
  for(const change of [m=>m.origin='http://localhost:36000',m=>m.origin='http://127.0.0.2:36000',m=>m.origin='https://127.0.0.1:36000',m=>m.origin='http://test:secret@127.0.0.1:36000',m=>m.channels[1].port=m.channels[0].port,m=>m.channels[0].remoteAddress='192.0.2.1',m=>m.readOnly=false]){const copy=structuredClone(manifest);change(copy);assert.throws(()=>validateTrial(copy,config));}
  assert.throws(()=>validateTrial(manifest,{...config,control:{...config.control,anotherFlag:false}}));
});
test('known browser revision requires matching completed receipt and uncertain or unknown revision is never resumed',()=>{
  const root=fs.mkdtempSync(path.join(os.tmpdir(),'specialized-fixture-'));
  try{
    const saved={schemaVersion:1,revisionId:'specialized-monitor-readonly-v1',points:38,devices:9,channels:3,alarms:17,controlTargets:0,publicationId:'publication',publicationStatus:'completed',purpose:'simulation',readOnly:true};
    const write=(name,value)=>fs.writeFileSync(path.join(root,name),JSON.stringify(value));write('provisioned.json',saved);assert.deepEqual(publishedFixture(root,saved.revisionId),saved);
    saved.revisionId='specialized-monitor-readonly-v2';write('provisioned.json',saved);assert.throws(()=>publishedFixture(root,saved.revisionId));
    const browser={...saved,scenarioProfile:'specialized-monitoring',projectId:'default-project',previousRevisionId:'specialized-monitor-readonly-v1'};write('browser-publication.json',browser);assert.deepEqual(publishedFixture(root,saved.revisionId),saved);
    write('browser-publication.json',{...browser,publicationId:'other-publication'});assert.throws(()=>publishedFixture(root,saved.revisionId));
    saved.revisionId='unknown-v3';write('provisioned.json',saved);assert.throws(()=>publishedFixture(root,saved.revisionId),/Unknown published/);
  }finally{fs.rmSync(root,{recursive:true,force:true});}
});
test('only first unaccepted telemetry may seed history; prior seed or acceptance never hides missing retained records',()=>{
  const root=fs.mkdtempSync(path.join(os.tmpdir(),'specialized-seed-'));
  try{
    requireInitialHistorySeed(root);
    for(const name of ['initial-history-seed.json','verified.json','acceptance.json','browser-publication.json','restart-before.json','restart-after.json']){
      const marker=path.join(root,name);fs.writeFileSync(marker,'{}');assert.throws(()=>requireInitialHistorySeed(root),/refusing to seed/);fs.unlinkSync(marker);
    }
  }finally{fs.rmSync(root,{recursive:true,force:true});}
});
