import test from 'node:test';
import assert from 'node:assert/strict';
import {chooseLocation,loadLocationCatalog,locationEntry,locationZoom,scopedLocations} from '../features/auxiliary/location-model.mjs';

const scene=(id,ids=[],extra={})=>({schemaVersion:1,projectId:'p',screenId:id,name:'不依赖名称',width:960,height:560,elements:ids.map((equipmentId,i)=>({id:'e'+i,kind:'ellipse',equipmentId})),...extra});
const entry=(id,ids,extra)=>locationEntry(scene(id,ids,extra),'1');
test('location discovery uses persisted equipment associations and follows a device to its floor',()=>{
  assert.equal(locationEntry(scene('looks-like-floor'), '1'),null);
  const entries=[entry('a',['smoke1','smoke2']),entry('b',['smoke3']),entry('c',['fan1'])];
  const context={stationId:'station1',equipmentIds:['smoke1','smoke2','smoke3'],selectedEquipmentId:'smoke3'};
  assert.deepEqual(scopedLocations(entries,context).map(e=>e.screenId),['a','b']);
  assert.equal(chooseLocation(entries,context),'b');
  assert.equal(chooseLocation(entries,context,'a'),'a'); // manual floor choice survives telemetry
  assert.equal(chooseLocation(entries,{...context,selectedEquipmentId:''}),'a');
  assert.equal(chooseLocation(entries,{equipmentIds:['unplaced']}),'');
  const cad=entry('cad',[],{cadBackground:{stationId:'station1'}});
  assert.equal(chooseLocation([cad],context),'cad');
  assert.equal(chooseLocation([cad],{...context,stationId:'foreign'}),'');
});
test('an over-budget floor cannot be automatically opened',()=>{
  const s=scene('large',['smoke1']);
  s.elements=Array.from({length:33},(_,i)=>({equipmentId:'smoke1',binding:{pointId:'p'+i,nodeId:'n',property:'value'}}));
  const e=locationEntry(s,'1');assert.equal(e.overBudget,true);
  assert.equal(chooseLocation([e],{equipmentIds:['smoke1']}),'');
});
test('catalog requests are bounded, skip ordinary screens, and preserve exact revisions',async()=>{
  const scenes=[scene('normal'),scene('floorA',['a']),scene('floorB',['b'])];let active=0,peak=0;
  const client={list:async()=>({revisionId:'r',screens:scenes.map(s=>({screenId:s.screenId,rowVersion:'1'}))}),get:async id=>{
    active++;peak=Math.max(peak,active);await new Promise(resolve=>setTimeout(resolve,5));active--;
    return {revisionId:'r',rowVersion:'1',scene:scenes.find(s=>s.screenId===id)};
  }};
  assert.deepEqual((await loadLocationCatalog(client,'r')).map(e=>e.screenId),['floorA','floorB']);
  assert.equal(peak,2);
  await assert.rejects(loadLocationCatalog(client,'changed'),/换版/);
  await assert.rejects(loadLocationCatalog({...client,get:async()=>({revisionId:'other',rowVersion:'1',scene:scenes[1]})},'r'),/版本/);
  await assert.rejects(loadLocationCatalog({...client,get:async()=>({revisionId:'r',rowVersion:'2',scene:scenes[1]})},'r'),/版本/);
});
test('denial and cancellation cannot turn a partial catalog into a usable result',async()=>{
  const denied=Object.assign(new Error('no permission'),{status:403});
  const client={list:async()=>({revisionId:'r',screens:[{screenId:'x',rowVersion:'1'}]}),get:async()=>{throw denied;}};
  await assert.rejects(loadLocationCatalog(client,'r'),error=>error===denied);
  const controller=new AbortController();controller.abort();
  await assert.rejects(loadLocationCatalog(client,'r',controller.signal),{name:'AbortError'});
  await assert.rejects(loadLocationCatalog({...client,list:async()=>({revisionId:'r',screens:Array.from({length:101},()=>({}))})},'r'),/100/);
});
test('fit-to-view respects both available width and available height',()=>{
  const s=scene('plan');const size={width:900,height:400},zoom=locationZoom(s,size);
  assert.ok(s.width*zoom<=size.width-16);assert.ok(s.height*zoom<=size.height-16);
  assert.equal(locationZoom(s,{width:2000,height:1200}),1);
});
