import test from 'node:test';
import assert from 'node:assert/strict';
import {createMonitoring} from '../features/auxiliary/monitoring.mjs';
import {applyMonitoringImport,createMonitoringImport,parseMonitoringImport,previewMonitoringImport,monitoringImportMaximumBytes} from '../features/auxiliary/monitoring-import.mjs';
import {validateDirectory} from '../features/equipment/model.mjs';
function fixture(){
 const device=id=>({equipmentId:id,stationId:'s',areaId:'zone',name:'同名设备',category:'general',code:id,description:'原说明',configurationStatus:'ready',attributeDefinitions:[{attributeId:'asset',name:'设备编号',type:'text',unit:'',required:false,maxLength:256}],attributeValues:[{attributeId:'asset',value:'原资产编号'}],slots:[{slotId:'raw',name:'原始槽不靠名称匹配',allowedPointTypes:['single_point'],unit:'',required:false}],pointBindings:[{bindingId:id+'-binding',slotId:'raw',pointId:id+'-point'}]});
 const directory={schemaVersion:1,projectId:'p',stations:[{stationId:'s',name:'站',code:'',description:''}],areas:[{areaId:'zone',stationId:'s',parentAreaId:'',type:'general',name:'防区',code:'',description:'',sortOrder:0}],equipment:[device('controller'),device('detector'),device('camera')]};
 const entry=(equipmentId,profileId,role)=>({equipmentId,auxiliaryMonitoring:{...createMonitoring(profileId),signals:[{role,slotId:'raw',pointId:equipmentId+'-point',unit:'',activeValue:false}]}});
 const manifest={schemaVersion:1,kind:'auxiliaryMonitoringImport',projectId:'p',devices:[entry('controller','fireController','fire'),entry('detector','fireDevice','fire'),entry('camera','camera','online')]};
 Object.assign(manifest.devices[1].auxiliaryMonitoring,{controllerEquipmentId:'controller',zoneAreaId:'zone',circuit:'L-1',relatedEquipmentIds:['camera']});
 const evidence={projectId:'p',revisionId:'d',revisionRowVersion:'9007199254740993',directoryRowVersion:'7',channels:[],points:directory.equipment.map(e=>({id:e.equipmentId+'-point',name:'原始量测',type:'single_point',unit:'',inputs:[]}))};
 return {directory,manifest,evidence,text:()=>JSON.stringify(manifest),preview:()=>previewMonitoringImport(JSON.stringify(manifest),directory,evidence,()=> 'new-binding')};
}
test('batch creates only local pending specialized mappings and retains all stable identities and original data',()=>{
 const f=fixture(),before=structuredClone(f.directory),plan=f.preview();assert.deepEqual(f.directory,before);assert.deepEqual(validateDirectory(plan.nextDirectory),[]);
 for(let i=0;i<3;i++){const next=plan.nextDirectory.equipment[i],old=before.equipment[i];assert.equal(next.configurationStatus,'pending');for(const key of ['equipmentId','stationId','areaId','name','category','code','description','attributeDefinitions','attributeValues','slots','pointBindings'])assert.deepEqual(next[key],old[key]);assert.equal(next.auxiliaryMonitoring.signals[0].activeValue,false);assert.equal(Object.hasOwn(next.auxiliaryMonitoring.signals[0],'pointId'),false);assert.equal(Object.hasOwn(next.auxiliaryMonitoring.signals[0],'unit'),false);}
 assert.equal(plan.nextDirectory.equipment[1].auxiliaryMonitoring.controllerEquipmentId,'controller');assert.equal(plan.nextDirectory.equipment[1].auxiliaryMonitoring.relatedEquipmentIds[0],'camera');assert.deepEqual(applyMonitoringImport(plan,f.directory,f.evidence),plan.nextDirectory);
});
test('explicit new role slot and binding use the existing authorized logical point, never create acquisition',()=>{
 const f=fixture();f.manifest.devices=f.manifest.devices.slice(0,1);f.manifest.devices[0].auxiliaryMonitoring.signals[0].slotId='explicit-new-slot';
 const plan=f.preview(),e=plan.nextDirectory.equipment[0];assert.equal(e.slots.length,2);assert.equal(e.pointBindings.length,2);assert.equal(e.pointBindings[1].pointId,'controller-point');assert.equal(e.pointBindings[1].bindingId,'new-binding');assert.deepEqual(f.evidence.points[0].inputs,[]);assert.equal(plan.changes[0].newSlots[0],'explicit-new-slot');
});
test('a single invalid device prevents the entire candidate, even after earlier devices were valid',()=>{
 const f=fixture(),before=structuredClone(f.directory);f.manifest.devices[2].equipmentId='not-authorized';assert.throws(f.preview,/不在当前目录/);assert.deepEqual(f.directory,before);
});
test('wrong project, absent catalog evidence, missing logical point, type and unit conflicts are rejected',()=>{
 for(const change of [f=>f.manifest.projectId='other',f=>f.manifest.devices[0].auxiliaryMonitoring.signals[0].pointId='missing',f=>f.evidence.points[0].type='double_point',f=>f.evidence.points[0].unit='V',f=>f.manifest.devices[0].auxiliaryMonitoring.signals[0].unit='V']){const f=fixture();change(f);assert.throws(f.preview);}
 const f=fixture();assert.throws(()=>previewMonitoringImport(f.text(),f.directory,null),/先完成/);assert.throws(()=>previewMonitoringImport(f.text(),f.directory,{...f.evidence,projectId:'other'}),/先完成/);
});
test('existing slot retarget and unbind are rejected while an explicit unbound new slot remains pending',()=>{
 for(const pointId of ['camera-point','']){const f=fixture();f.manifest.devices[0].auxiliaryMonitoring.signals[0].pointId=pointId;assert.throws(f.preview,/改绑或解绑/);}
 const f=fixture();f.manifest.devices=[f.manifest.devices[0]];Object.assign(f.manifest.devices[0].auxiliaryMonitoring.signals[0],{slotId:'unbound',pointId:''});const plan=f.preview();assert.equal(plan.changes[0].newBindings.length,0);assert.equal(plan.nextDirectory.equipment[0].slots.at(-1).slotId,'unbound');assert.equal(plan.nextDirectory.equipment[0].configurationStatus,'pending');
});
test('new measurement slots preserve actual point type and exact unit without numeric coercion',()=>{
 const f=fixture();f.manifest.devices=[f.manifest.devices[0]];f.manifest.devices[0].auxiliaryMonitoring={...createMonitoring('arrester'),signals:[{role:'dischargeCount',slotId:'count',pointId:'counter',unit:'次'}]};f.evidence.points.push({id:'counter',name:'累计量',type:'counter',unit:'次',inputs:[]});const next=f.preview().nextDirectory.equipment[0];assert.deepEqual(next.slots.at(-1).allowedPointTypes,['counter']);assert.equal(next.slots.at(-1).unit,'次');assert.equal(next.auxiliaryMonitoring.signals[0].activeValue,undefined);
});
test('type replacements and removed role mappings preserve old slots and original bindings',()=>{
 const f=fixture(),first=f.preview().nextDirectory;f.directory=first;f.manifest.devices=[{equipmentId:'detector',auxiliaryMonitoring:{...createMonitoring('access'),zoneAreaId:'zone',signals:[{role:'open',slotId:'raw',pointId:'detector-point',unit:'',activeValue:true}]}}];
 const plan=previewMonitoringImport(f.text(),first,f.evidence);assert.equal(plan.changes[0].before.auxiliaryMonitoring.signals[0].role,'fire');assert.equal(plan.changes[0].after.auxiliaryMonitoring.signals[0].role,'open');assert.deepEqual(plan.changes[0].after.pointBindings,first.equipment[1].pointBindings);
});
test('cross-station topology and relation changes are rejected after the complete batch is built',()=>{
 for(const change of [f=>f.manifest.devices[1].auxiliaryMonitoring.controllerEquipmentId='camera',f=>f.manifest.devices[1].auxiliaryMonitoring.relatedEquipmentIds=['controller'],f=>f.manifest.devices[1].auxiliaryMonitoring.relatedEquipmentIds=['camera','camera'],f=>f.manifest.devices[1].auxiliaryMonitoring.zoneAreaId='missing',f=>{f.directory.stations.push({stationId:'s2',name:'站2',code:'',description:''});f.directory.equipment[2].stationId='s2';f.directory.equipment[2].areaId='';}]){const f=fixture();change(f);assert.throws(f.preview,/候选目录校验失败/);}
});
test('unconfirmed or string polarity, duplicate roles, duplicate slots and unknown roles fail whole preview',()=>{
 for(const change of [m=>delete m.signals[0].activeValue,m=>m.signals[0].activeValue='false',m=>m.signals.push({...m.signals[0]}),m=>m.signals.push({...m.signals[0],role:'fault'}),m=>m.signals[0].role='name-guessed']){const f=fixture();change(f.manifest.devices[0].auxiliaryMonitoring);assert.throws(f.preview);}
});
test('a local edit or replacement catalog object makes an old preview unusable',()=>{
 const f=fixture(),plan=f.preview();f.directory.equipment[1].description='新改动';assert.throws(()=>applyMonitoringImport(plan,f.directory,f.evidence),/重新预览/);
 const g=fixture(),p=g.preview();assert.throws(()=>applyMonitoringImport(p,g.directory,structuredClone(g.evidence)),/重新预览/);assert.throws(()=>applyMonitoringImport(p,g.directory,null),/重新预览/);
});
test('reimport uses original slot and binding identities and leaves unlisted devices untouched',()=>{
 const f=fixture(),first=f.preview().nextDirectory,text=createMonitoringImport(first),second=previewMonitoringImport(text,first,f.evidence,()=>{throw Error('must not allocate');});assert.deepEqual(second.nextDirectory,first);
 const body=JSON.parse(text);body.devices=body.devices.slice(0,1);const one=previewMonitoringImport(JSON.stringify(body),f.directory,f.evidence);assert.deepEqual(one.nextDirectory.equipment[1],f.directory.equipment[1]);
});
test('strict format rejects unknown versions/fields, duplicate IDs and duplicate decoded JSON keys',()=>{
 const f=fixture();for(const body of [{...f.manifest,schemaVersion:2},{...f.manifest,url:'https://device'},{...f.manifest,devices:[f.manifest.devices[0],f.manifest.devices[0]]}])assert.throws(()=>parseMonitoringImport(JSON.stringify(body)));
 assert.throws(()=>parseMonitoringImport(f.text().replace('"schemaVersion":1','"schemaVersion":1,"schemaVersion":1')),/重复对象键/);
 assert.throws(()=>parseMonitoringImport(f.text().replace('"projectId":"p"','"projectId":"p","\\u0070rojectId":"p"')),/重复对象键/);
 const other=JSON.parse(f.text());other.devices[0].auxiliaryMonitoring.signals[0].remoteAddress='127.0.0.1';assert.throws(()=>parseMonitoringImport(JSON.stringify(other)));
});
test('UTF8 byte/depth/device budgets and invalid JSON are checked before candidate construction',()=>{
 assert.throws(()=>parseMonitoringImport(' '.repeat(monitoringImportMaximumBytes+1)),/512KiB/);assert.throws(()=>parseMonitoringImport('中'.repeat(180000)),/512KiB/);assert.throws(()=>parseMonitoringImport('['.repeat(17)+']'.repeat(17)),/16层/);assert.throws(()=>parseMonitoringImport('{broken'),/有效JSON/);
 const f=fixture();f.manifest.devices=Array.from({length:129},(_,i)=>({...f.manifest.devices[0],equipmentId:`device-${i}`}));assert.throws(()=>parseMonitoringImport(f.text()),/128台/);
});
test('HTML-like inert external IDs survive as plain data and generated binding collisions fail atomically',()=>{
 const f=fixture();Object.assign(f.manifest.devices[2].auxiliaryMonitoring,{externalSystemId:'video',externalObjectId:'<img src=x onerror=alert(1)>'});assert.equal(f.preview().nextDirectory.equipment[2].auxiliaryMonitoring.externalObjectId,'<img src=x onerror=alert(1)>');
 f.manifest.devices[0].auxiliaryMonitoring.signals[0].slotId='new';assert.throws(()=>previewMonitoringImport(f.text(),f.directory,f.evidence,()=> 'detector-binding'),/绑定 ID 重复/);
});


test('changing a referenced fire controller type is rejected even when that referencing device is not in the import',()=>{
 const f=fixture(),directory=f.preview().nextDirectory,body=JSON.parse(createMonitoringImport(directory));body.devices=body.devices.slice(0,1);body.devices[0].auxiliaryMonitoring.profileId='camera';body.devices[0].auxiliaryMonitoring.signals[0].role='online';assert.throws(()=>previewMonitoringImport(JSON.stringify(body),directory,f.evidence),/消防主机引用/);
});
test('an existing narrow slot must accept the actual point type within a multi-type role',()=>{
 const f=fixture();f.manifest.devices=[f.manifest.devices[0]];f.manifest.devices[0].auxiliaryMonitoring={...createMonitoring('patrol'),signals:[{role:'result',slotId:'raw',pointId:'controller-point',unit:''}]};f.directory.equipment[0].slots[0].allowedPointTypes=['enumeration'];f.evidence.points[0].type='text';assert.throws(f.preview,/已有槽类型/);
});
test('candidate slot and relation budgets are enforced before any local mutation',()=>{
 const f=fixture();f.directory.equipment[0].slots=Array.from({length:128},(_,i)=>({slotId:i?'slot-'+i:'raw',name:'槽',allowedPointTypes:['single_point'],unit:'',required:false}));f.manifest.devices=f.manifest.devices.slice(0,1);f.manifest.devices[0].auxiliaryMonitoring.signals[0].slotId='new-overflow';assert.throws(f.preview,/候选目录校验失败/);assert.equal(f.directory.equipment[0].slots.length,128);
});
