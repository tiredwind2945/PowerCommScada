import test from 'node:test';
import assert from 'node:assert/strict';
import {createMonitoring,configureMonitoring,validateMonitoringDirectory,projectMonitoring} from '../features/auxiliary/monitoring.mjs';
import {validateDirectory} from '../features/equipment/model.mjs';
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
import {monitoringDetailHTML,monitoringContextHTML} from '../features/auxiliary/monitoring-render.mjs';

function fixture(){
  const directory={schemaVersion:1,projectId:'p',stations:[{stationId:'s',name:'站',code:'',description:''},{stationId:'other',name:'另一站',code:'',description:''}],areas:[{areaId:'zone',stationId:'s',parentAreaId:'',type:'general',name:'防火一区',code:'',description:'',sortOrder:0}],equipment:[]};
  for(const [equipmentId,profileId,role] of [['controller','fireController','fire'],['detector','fireDevice','fire'],['camera','camera','online'],['door','access','open']]){
    const m={...createMonitoring(profileId),signals:[{role,slotId:'input',activeValue:false}]};
    if(profileId==='fireDevice')Object.assign(m,{controllerEquipmentId:'controller',circuit:'L-1',zoneAreaId:'zone',relatedEquipmentIds:['camera']});
    if(profileId==='access')m.zoneAreaId='zone';
    directory.equipment.push({equipmentId,stationId:'s',areaId:'zone',name:equipmentId,category:'general',code:'',description:'',configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots:[{slotId:'input',name:'可以重命名',allowedPointTypes:['single_point'],unit:'',required:false}],pointBindings:[{bindingId:equipmentId+'-binding',slotId:'input',pointId:equipmentId+'-point'}],auxiliaryMonitoring:m});
  }
  return directory;
}
const row=(value=false)=>({slotId:'input',allowedPointTypes:['single_point'],unit:'',label:'重命名不改变角色',typedValue:{kind:'singlePoint',value},pointId:'detector-point',value:String(value),current:true,status:'当前有效',quality:'良好',sourceTime:'源时标',receivedTime:'接收时标'});
test('a complete subsystem directory is accepted through the actual equipment model without changing identities',()=>{
  const directory=fixture(),before=structuredClone(directory);
  assert.deepEqual(validateDirectory(directory),[]);assert.deepEqual(directory,before);
  const old={...directory,equipment:directory.equipment.map(({auxiliaryMonitoring,...e})=>e)};
  assert.deepEqual(validateDirectory(old),[]);assert.equal(JSON.stringify(old).includes('auxiliaryMonitoring'),false);
});
test('profile configuration preserves existing slots and bindings and requires explicit boolean polarity',()=>{
  const e=fixture().equipment[1],before=structuredClone(e);delete e.auxiliaryMonitoring;
  const next=configureMonitoring(e,'fireDevice',()=> 'new-input');
  assert.equal(next.slots.length,e.slots.length+1);assert.deepEqual(next.pointBindings,before.pointBindings);
  assert.deepEqual(next.slots[0],before.slots[0]);assert.equal(next.auxiliaryMonitoring.signals[0].activeValue,undefined);
  const directory=fixture();directory.equipment[1]=next;
  assert.match(validateDirectory(directory).join(' '),/极性/);
  assert.deepEqual(configureMonitoring(next,'fireDevice').slots,next.slots);
});
test('topology and association edits cannot leave cross-station, wrong-kind, duplicate or dangling references',()=>{
  const changes=[d=>d.equipment.shift(),d=>d.equipment[0].auxiliaryMonitoring.profileId='camera',d=>d.equipment[0].stationId='other',d=>d.areas.splice(0,1),d=>d.equipment[1].auxiliaryMonitoring.relatedEquipmentIds.push('camera'),d=>d.equipment[1].auxiliaryMonitoring.relatedEquipmentIds=['door'],d=>d.equipment[2].auxiliaryMonitoring.relatedEquipmentIds=['camera'],d=>d.equipment[1].auxiliaryMonitoring.circuit='',d=>d.equipment[3].auxiliaryMonitoring.zoneAreaId=''];
  for(const change of changes){const d=fixture();change(d);assert.ok(validateDirectory(d).length>0);}
});
test('pending allows missing configuration while supplied roles, polarity and references remain strict',()=>{
  const d=fixture(),e=d.equipment[1];e.configurationStatus='pending';e.auxiliaryMonitoring=createMonitoring('fireDevice');assert.deepEqual(validateDirectory(d),[]);
  e.auxiliaryMonitoring.signals=[{role:'fire',slotId:'input',activeValue:0}];assert.match(validateDirectory(d).join(' '),/极性/);
  e.auxiliaryMonitoring.signals=[{role:'fire',slotId:'missing',activeValue:true}];assert.match(validateDirectory(d).join(' '),/缺失/);
  e.auxiliaryMonitoring={...createMonitoring('gis'),signals:[{role:'pressure',slotId:'input',activeValue:false}]};assert.ok(validateDirectory(d).length);
});
test('inverse polarity and stable slot binding drive fire status without creating an alarm or action',()=>{
  const directory=fixture(),e=directory.equipment[1],m=projectMonitoring(e,[row(false)],directory);
  assert.equal(m.roles[0].value,'火警');assert.equal(m.tone,'danger');assert.equal(m.current,true);
  assert.equal(m.controller.id,'controller');assert.equal(m.zone.id,'zone');assert.equal(m.related[0].id,'camera');
  e.name='门禁改名';e.slots[0].name='改名后的槽';assert.equal(projectMonitoring(e,[row(false)],directory).tone,'danger');
  assert.equal(projectMonitoring(e,[row(true)],directory).roles[0].value,'无火警');
});
test('preview, stale, missing or wrong-typed observations cannot display current subsystem status',()=>{
  const d=fixture(),e=d.equipment[1];
  for(const [rows,options] of [[[],{}],[[{...row(),current:false,status:'陈旧'}],{}],[[{...row(),typedValue:{kind:'text',value:'false'}}],{}],[[row()],{preview:true}]]){
    const m=projectMonitoring(e,rows,d,options);assert.equal(m.current,false);assert.equal(m.tone,'unknown');assert.equal(m.roles[0].value,'—');
  }
});
test('professional counters and numeric values retain exact values, units and separate timestamps',()=>{
  const d=fixture(),e=d.equipment[0];e.auxiliaryMonitoring={...createMonitoring('arrester'),signals:[{role:'dischargeCount',slotId:'input'}]};e.slots[0].allowedPointTypes=['counter'];e.slots[0].unit='次';
  const observation={...row(),unit:'次',typedValue:{kind:'uint64',value:'18446744073709551615'}};
  const m=projectMonitoring(e,[observation],d);assert.equal(m.roles[2].value,'18446744073709551615');assert.equal(m.roles[2].unit,'次');assert.equal(m.roles[2].sourceTime,'源时标');assert.equal(m.roles[2].receivedTime,'接收时标');
});
test('media association displays source status and escaped metadata without external navigation or execution',()=>{
  const d=fixture(),e=d.equipment[2];e.auxiliaryMonitoring.externalSystemId='video';e.auxiliaryMonitoring.externalObjectId='<img src=x onerror=alert(1)>';
  const m=projectMonitoring(e,[row(true)],d),html=monitoringDetailHTML({specialized:m});
  assert.equal(m.roles[0].value,'离线');assert.equal(m.tone,'warning');assert.match(html,/视频平台尚未接入/);assert.match(html,/&lt;img/);assert.doesNotMatch(html,/<img|<iframe|<video|href=|布防|开门|data-action=/);
  assert.match(monitoringContextHTML({specialized:projectMonitoring(d.equipment[1],[row()],d)}),/主机：controller.*回路：L-1.*防火一区/);
});
test('formal projection uses granted real readings and clears specialized status when point access disappears',()=>{
  const directory=fixture(),e=directory.equipment[1],pointId=e.pointBindings[0].pointId;
  const point={pointId,name:'真实点',unit:'',metadataRevisionId:'r',sourceStatus:'active',sources:[{nodeId:'n',channelId:'c',bindingId:'source',enabled:true}],canReadRealtime:true};
  const reading={confirmed:true,state:{configRevision:'r',availability:'current',point:{value:{kind:'singlePoint',value:false},quality:{validity:'good',freshness:'fresh',test:false,substituted:false},sourceTime:null,receivedTime:{seconds:'1792100000',nanos:17}}}};
  const project=(props={})=>projectAuxiliarySnapshot({directory,revisionId:'r',points:[point],readings:{[JSON.stringify(['n',pointId])]:reading},alarms:[],...props}).devices.find(d=>d.id===e.equipmentId);
  const model=project();assert.equal(model.module,'fire');assert.equal(model.status,'danger');assert.equal(model.activeAlarm,false);assert.equal(model.specialized.roles[0].value,'火警');
  assert.equal(project({points:[{...point,canReadRealtime:false}]}).status,'offline');
  assert.equal(project({readings:{}}).specialized.roles[0].value,'—');
  const alarm={rule:{ruleId:'a',pointId,kind:'booleanEquals'},state:{active:true,synchronized:false,indeterminate:true,acknowledged:false,occurrenceId:'o'}};
  assert.equal(project({alarms:[alarm]}).status,'offline');
});
test('unknown monitoring payloads and nonpaired external identifiers are rejected before saving',()=>{
  for(const mutate of [m=>m.schemaVersion=2,m=>m.extra=true,m=>m.externalSystemId='video',m=>m.signals[0].activeValue='false',m=>m.signals.push({...m.signals[0]})]){
    const d=fixture();mutate(d.equipment[1].auxiliaryMonitoring);assert.ok(validateMonitoringDirectory(d).length);
  }
});
test('fire monitoring accepts only actually provided communication, feedback or supervisory roles without inventing fire status',()=>{
  const d=fixture(),host=d.equipment[0],device=d.equipment[1];
  host.auxiliaryMonitoring.signals=[{role:'online',slotId:'input',activeValue:true}];
  assert.deepEqual(configureMonitoring(host,'fireController').slots,host.slots);
  assert.deepEqual(configureMonitoring(host,'fireController').auxiliaryMonitoring.signals,host.auxiliaryMonitoring.signals);
  for(const role of ['feedback','supervisory']){
    device.auxiliaryMonitoring.signals=[{role,slotId:'input',activeValue:true}];
    assert.deepEqual(validateDirectory(d),[]);
    const m=projectMonitoring(device,[row(false)],d);
    assert.equal(m.current,true);assert.equal(m.roles.find(r=>r.id==='fire').status,'未配置');
    assert.equal(m.roles.find(r=>r.id==='fire').value,'—');assert.notEqual(m.status,'无火警');
  }
  const online=projectMonitoring(host,[row(true)],d),offline=projectMonitoring(host,[row(false)],d);
  assert.equal(online.roles.find(r=>r.id==='online').value,'通信正常');assert.equal(online.tone,'normal');
  assert.equal(offline.roles.find(r=>r.id==='online').value,'通信异常');assert.equal(offline.tone,'danger');
  assert.equal(projectMonitoring(host,[{...row(false),current:false,status:'陈旧'}],d).tone,'unknown');
  host.auxiliaryMonitoring.signals=[];assert.ok(validateDirectory(d).length);
});
