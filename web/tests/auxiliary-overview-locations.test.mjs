import test from 'node:test';
import assert from 'node:assert/strict';
import {locationEntry} from '../features/auxiliary/location-model.mjs';
import {overviewLocations,authorizeOverviewLocation} from '../features/auxiliary/overview-locations.mjs';
const devices=['fire','sensor','upstairs','foreign'].map(equipmentId=>({equipmentId,stationId:equipmentId==='foreign'?'other':'s',pointBindings:[{pointId:equipmentId+'.value'},{pointId:equipmentId+'.fault'}]}));
function entry(screenId,background,equipmentIds){const scene={screenId,name:'不能按名称猜楼层',width:960,height:560,background,elements:[{id:'wall',kind:'rectangle',x:0,y:0,width:960,height:560},...equipmentIds.map(equipmentId=>({id:'shared-id',groupId:'g',equipmentId,kind:'ellipse',x:10,y:20,width:20,height:20,binding:{pointId:equipmentId+'.value',nodeId:'n',property:'value'}}))]};return {...locationEntry(scene,'7'),scene};}
const catalog=[entry('fire','first',['fire']),entry('sensor','first',['sensor']),entry('upper','second',['upstairs']),entry('foreign','first',['foreign'])];
const artwork=entry=>({scope:entry.scene.background==='first'?'floor1':'floor2',tabLabel:entry.scene.background==='first'?'控制楼 1F':'控制楼 2F'});
const context={stationId:'s',equipmentIds:devices.map(device=>device.equipmentId)};
test('homepage floor tabs combine authorized published placements by recognized background within the current station',()=>{
  const before=structuredClone(catalog),groups=overviewLocations(catalog,devices,context,artwork);
  assert.deepEqual(groups.map(group=>[group.id,group.label]),[['floor1','控制楼 1F'],['floor2','控制楼 2F']]);
  assert.deepEqual(groups[0].entries.map(entry=>entry.screenId),['fire','sensor']);
  assert.equal(groups[0].scene.elements.filter(element=>!element.equipmentId).length,1);
  assert.equal(new Set(groups[0].scene.elements.map(element=>element.id)).size,groups[0].scene.elements.length);
  assert.deepEqual(new Set(groups[0].pointIds),new Set(['fire.value','fire.fault','sensor.value','sensor.fault']));
  assert.deepEqual(catalog,before);
  const mixed=overviewLocations([entry('mixed','first',['fire','foreign'])],devices,context,artwork)[0];
  assert.deepEqual(new Set(mixed.scene.elements.map(element=>element.equipmentId).filter(Boolean)),new Set(['fire']));
});
test('module filters retain floor tabs and remove other modules from both placements and subscriptions',()=>{
  const groups=overviewLocations(catalog,devices,{...context,equipmentIds:['fire']},artwork);
  assert.equal(groups.length,2);assert.deepEqual(groups[0].pointIds,['fire.value','fire.fault']);
  assert.equal(groups[1].scene.elements.some(element=>element.equipmentId),false);assert.deepEqual(groups[1].pointIds,[]);
});
test('an equipment floor can cover all 581 points using the existing bounded auxiliary view budget',()=>{
  const bound=devices.map((device,i)=>({...device,pointBindings:Array.from({length:i===0?581:0},(_,i)=>({pointId:'p-'+i}))}));
  const group=overviewLocations(catalog,bound,context,artwork)[0];assert.equal(group.pointIds.filter(id=>id.startsWith('p-')).length,581);assert.equal(group.overBudget,false);
});
test('unrecognized drawings retain their real names; over-budget input and overview groups do not invent accessible floors',()=>{
  const groups=overviewLocations(catalog,devices,context,()=>null);assert.deepEqual(groups.map(group=>group.id),['scene:fire','scene:sensor','scene:upper']);
  assert.equal(overviewLocations(catalog.map(entry=>({...entry,overBudget:true})),devices,context,artwork).length,0);
  const huge=devices.map(device=>({...device,pointBindings:Array.from({length:1025},(_,i)=>({pointId:device.equipmentId+i}))}));
  assert.equal(overviewLocations(catalog,huge,context,artwork)[0].overBudget,true);
});
test('opening a floor reauthorizes every actual source scene at bounded concurrency and rejects denied or changed versions',async()=>{
  const group=overviewLocations(catalog,devices,context,artwork)[0],signal=new AbortController().signal;let active=0,peak=0;const calls=[];
  const client={get:async id=>{calls.push(id);peak=Math.max(peak,++active);await new Promise(resolve=>setImmediate(resolve));active--;return {revisionId:'r',rowVersion:'7'};}};
  await authorizeOverviewLocation(group,client,'r',signal);assert.deepEqual(calls,['fire','sensor']);assert.equal(peak,2);
  await assert.rejects(authorizeOverviewLocation(group,{get:async()=>({revisionId:'r2',rowVersion:'7'})},'r',signal),/版本/);
  const denied=Object.assign(new Error('denied'),{status:403});await assert.rejects(authorizeOverviewLocation(group,{get:async()=>{throw denied;}},'r',signal),error=>error===denied);
  const aborted=new AbortController();aborted.abort();await assert.rejects(authorizeOverviewLocation(group,client,'r',aborted.signal),{name:'AbortError'});
});
test('unplaced PDF pages retain every authorized image as distinct project references without point subscriptions',async()=>{
  const entries=Array.from({length:6},(_,i)=>{const scene={screenId:'pdf-'+i,name:'参考平面 '+(6-i),width:960,height:560,resources:[{id:'resource-'+i,mediaType:'image/jpeg',dataBase64:'image-'+i}],elements:[{id:'image-'+i,kind:'image',resourceId:'resource-'+i}]};return {...locationEntry(scene,'7'),scene};});
  const before=structuredClone(entries),groups=overviewLocations(entries,devices,context,()=>null);
  assert.equal(groups.length,6);assert.deepEqual(groups.map(g=>g.label),Array.from({length:6},(_,i)=>'参考平面 '+(i+1)));
  for(const group of groups){
    assert.equal(group.projectReference,true);assert.equal(group.entries.length,1);assert.deepEqual(group.pointIds,[]);
    assert.equal(group.scene.resources[0].id,group.scene.elements[0].resourceId);assert.deepEqual(group.scene.elements.filter(e=>e.equipmentId),[]);
    await assert.rejects(authorizeOverviewLocation(group,{get:async()=>{throw Object.assign(Error('denied'),{status:403});}},'r',new AbortController().signal),error=>error.status===403);
  }
  assert.deepEqual(entries,before);
});
