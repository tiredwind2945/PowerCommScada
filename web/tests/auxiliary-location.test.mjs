import test from 'node:test';
import assert from 'node:assert/strict';
import {chooseLocation,loadLocationCatalog,locationEntry,locationZoom,scopedLocations,locationPointIds,scopedLocationModels} from '../features/auxiliary/location-model.mjs';

const scene=(id,ids=[],extra={})=>({schemaVersion:1,projectId:'p',screenId:id,name:'不依赖名称',width:960,height:560,elements:ids.map((equipmentId,i)=>({id:'e'+i,kind:'ellipse',equipmentId})),...extra});
const entry=(id,ids,extra)=>locationEntry(scene(id,ids,extra),'1');
test('module map uses the same device scope as the filtered directory, including an empty search result',()=>{
  const models=[{id:'fire'},{id:'environment'},{id:'security'}];
  assert.deepEqual([...scopedLocationModels(models,{equipmentIds:['fire']}).keys()],['fire']);
  assert.equal(scopedLocationModels(models,{equipmentIds:[]}).size,0);
  assert.deepEqual([...scopedLocationModels(models,{equipmentIds:['missing']}).keys()],[]);
  assert.equal(scopedLocationModels(models,{}).size,3);
  assert.deepEqual(models,[{id:'fire'},{id:'environment'},{id:'security'}]);
});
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
test('published raster reference drawings remain visible without inventing station or device positions',()=>{
  const drawing=scene('pdf',[],{resources:[{id:'page',mediaType:'image/jpeg'}],elements:[{id:'image',kind:'image',resourceId:'page'}]});
  const reference=locationEntry(drawing,'3');
  assert.equal(reference.projectReference,true);assert.equal(reference.stationId,'');assert.deepEqual(reference.equipmentIds,[]);
  assert.deepEqual(scopedLocations([reference],{stationId:'s',equipmentIds:['unplaced']}),[reference]);
  assert.equal(chooseLocation([reference],{stationId:'s',equipmentIds:['unplaced']}),'pdf');
  assert.deepEqual(locationPointIds(drawing,[{equipmentId:'unplaced',pointBindings:[{pointId:'unplaced.p'}]}]),[]);
  const placed=entry('placement',['device']);
  assert.equal(chooseLocation([reference,placed],{equipmentIds:['device']}),'placement');
  // An image must not turn another station's placements or unassociated live
  // points into a project reference. Invalid resource references are not pages.
  assert.equal(locationEntry({...drawing,elements:[...drawing.elements,{id:'value',kind:'value',binding:{pointId:'p',nodeId:'n',property:'value'}}]},'3'),null);
  assert.equal(locationEntry({...drawing,resources:[]},'3'),null);
  const foreign=locationEntry({...drawing,elements:[...drawing.elements,{id:'marker',kind:'ellipse',equipmentId:'foreign'}]},'3');
  assert.equal(foreign.projectReference,false);assert.deepEqual(scopedLocations([foreign],{equipmentIds:['device']}),[]);
});
test('floor placements retain every bound device point across 32-point subscriptions',()=>{
  const devices=Array.from({length:70},(_,i)=>({equipmentId:'device-'+i,pointBindings:Array.from({length:3},(_,j)=>({pointId:`point-${i}-${j}`}))}));
  const plan=scene('floor',devices.map(d=>d.equipmentId));
  const points=locationPointIds(plan,devices);
  assert.equal(points.length,210);assert.ok(points.includes('point-69-2'));
  assert.deepEqual(locationPointIds(plan,[...devices,{equipmentId:'elsewhere',pointBindings:[{pointId:'foreign'}]}]),points);
});
test('catalog requests are bounded, skip ordinary screens, and preserve exact revisions',async()=>{
  const scenes=[scene('normal'),scene('floorA',['a']),scene('floorB',['b'])];let active=0,peak=0;
  const client={list:async()=>({revisionId:'r',screens:scenes.map(s=>({screenId:s.screenId,rowVersion:'1',name:s.screenId==='floorA'?'1F':s.name}))}),get:async id=>{
    active++;peak=Math.max(peak,active);await new Promise(resolve=>setTimeout(resolve,5));active--;
    return {revisionId:'r',rowVersion:'1',scene:scenes.find(s=>s.screenId===id)};
  }};
  const catalog=await loadLocationCatalog(client,'r',undefined,{retainScenes:true});
  assert.deepEqual(catalog.map(e=>e.screenId),['floorA','floorB']);
  assert.equal(catalog[0].name,'1F');
  assert.equal(catalog[0].scene.name,scenes[1].name);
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
