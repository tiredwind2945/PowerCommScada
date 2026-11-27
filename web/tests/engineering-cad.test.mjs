import test from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {parseCadDxf} from '../features/screens/cad-layout.mjs';
import {validateCadBackground,fitCadTransform,refitCadScene,sceneToCad} from '../features/screens/cad-background.mjs';
import {validateScene,moveElements} from '../features/screens/model.mjs';
import {makeCadScene,placeCadEquipment,removeCadEquipment,fetchEngineeringDrawing,moveCadEquipment,confirmCadEquipmentPosition} from '../features/screens/engineering/cad-engineering.mjs';
import {createCadWorkerClient} from '../features/screens/cad-worker-client.mjs';
import {readSetupFile} from '../features/project/setup-client.mjs';
globalThis.crypto ||= webcrypto;
const dxf=['0','SECTION','2','HEADER','9','$INSUNITS','70','6','0','ENDSEC','0','SECTION','2','ENTITIES','0','LINE','8','WALL','10','0','20','0','11','30','21','20','0','TEXT','8','WALL','10','10','20','10','1','设备室','0','ENDSEC','0','EOF',''].join('\n');
const file={fileId:'file-floor1',name:'一层.dxf',sha256:'a'.repeat(64)};
const plan=()=>parseCadDxf(dxf);
const blank=()=>makeCadScene({projectId:'p',file,plan:plan(),stationId:'station-1',unitsConfirmed:true});
const device={equipmentId:'device-1',name:'消防设备',slots:[{slotId:'slot-1',name:'状态'}],pointBindings:[{slotId:'slot-1',pointId:'point-1'}]};
const points=[{pointId:'point-1',name:'状态',unit:'',nodes:['node-1']}];
test('DXF becomes an embedded background only after explicit unit/location confirmation',()=>{
  assert.throws(()=>makeCadScene({projectId:'p',file,plan:plan(),stationId:'station-1'}),/确认/);
  const scene=blank();assert.deepEqual(validateScene(scene),[]);assert.deepEqual(scene.elements,[]);
  assert.deepEqual(validateCadBackground(scene.cadBackground),[]);
  for(const field of ['url','script','svg'])assert.ok(validateCadBackground({...scene.cadBackground,[field]:'untrusted'}).length);
  assert.ok(validateCadBackground({...scene.cadBackground,unitsConfirmed:false}).length);
});
test('placing and moving real equipment preserves stable identities and typed point references',()=>{
  const original=blank(),scene=placeCadEquipment(original,device,points,{x:250,y:200});
  assert.deepEqual(validateScene(scene),[]);assert.equal(original.elements.length,0);
  assert.ok(scene.elements.every(e=>e.equipmentId==='device-1'));assert.equal(scene.elements.filter(e=>e.binding).length,1);
  assert.equal(scene.elements.find(e=>e.binding).binding.pointId,'point-1');
  const moved=moveElements(scene,[scene.elements[0].id],100,80,false);assert.deepEqual(moved.elements.map(e=>e.id),scene.elements.map(e=>e.id));assert.equal(moved.elements[1].x,scene.elements[1].x+100);
  assert.throws(()=>placeCadEquipment(scene,device,points,{x:0,y:0}),/已在当前画面/);
  assert.throws(()=>placeCadEquipment(original,device,[{...points[0],nodes:[]}],{x:0,y:0}),/唯一采集节点/);
  assert.equal(removeCadEquipment(scene,'device-1').elements.length,0);assert.equal(device.pointBindings.length,1);
});
test('replacing source geometry retains manual placement and refit preserves world anchors',()=>{
  const scene=placeCadEquipment(blank(),device,points,{x:250,y:200}),updated=plan();updated.bounds=[0,0,60,40];
  const replaced=makeCadScene({projectId:'p',file:{...file,sha256:'b'.repeat(64)},plan:updated,stationId:'station-1',existing:scene,unitsConfirmed:true});
  assert.deepEqual(replaced.elements,scene.elements);assert.deepEqual(replaced.cadBackground.transform,scene.cadBackground.transform);
  assert.equal(replaced.cadBackground.sourceFileId,scene.cadBackground.sourceFileId);
  const before=sceneToCad(replaced.elements[0],replaced.cadBackground.transform),refit=refitCadScene(replaced,fitCadTransform(updated.bounds));
  const after=sceneToCad(refit.elements[0],refit.cadBackground.transform);assert.ok(Math.abs(before[0]-after[0])<1e-9);assert.ok(Math.abs(before[1]-after[1])<1e-9);
  assert.deepEqual(refit.elements.map(e=>e.id),scene.elements.map(e=>e.id));
});
test('moving a provisional equipment group marks a manual position and preserves its identity and point bindings',()=>{
  const original=placeCadEquipment(blank(),device,points,{x:250,y:200});
  for(const e of original.elements)e.placementStatus='provisional';
  const moved=moveCadEquipment(original,device.equipmentId,40,25);
  assert.deepEqual(moved.elements.map(e=>e.id),original.elements.map(e=>e.id));
  assert.deepEqual(moved.elements.filter(e=>e.binding).map(e=>e.binding),original.elements.filter(e=>e.binding).map(e=>e.binding));
  assert.ok(moved.elements.every(e=>e.placementStatus==='manual'));assert.ok(original.elements.every(e=>e.placementStatus==='provisional'));
  assert.equal(moved.elements[0].x,290);assert.equal(moved.elements[0].y,225);assert.deepEqual(validateScene(moved),[]);
  const orphan=structuredClone(moved);delete orphan.elements[0].equipmentId;assert.ok(validateScene(orphan).length);
  const invalid=structuredClone(moved);invalid.elements[0].placementStatus='surveyed';assert.ok(validateScene(invalid).length);
});
test('confirming the current position changes only the selected provisional markers',()=>{
  const first=placeCadEquipment(blank(),device,points,{x:250.25,y:200.125});
  const original=placeCadEquipment(first,{...device,equipmentId:'device-2',pointBindings:[]},points,{x:500,y:400});
  const provisional={...original,elements:original.elements.map(element=>({...element,placementStatus:'provisional'}))};
  const expected=structuredClone(provisional);
  expected.elements.filter(element=>element.equipmentId===device.equipmentId).forEach(element=>{element.placementStatus='manual';});
  assert.deepEqual(confirmCadEquipmentPosition(provisional,device.equipmentId),expected);
  assert.ok(provisional.elements.every(element=>element.placementStatus==='provisional'));
  assert.deepEqual(validateScene(expected),[]);
});
test('engineering original reads use scoped download and verify exact bytes before conversion',async()=>{
  const bytes=new TextEncoder().encode(dxf),sha256=Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',bytes)),b=>b.toString(16).padStart(2,'0')).join('');let url;
  const fetcher=async u=>{url=u;return {ok:true,arrayBuffer:async()=>bytes.buffer};};
  const original=await fetchEngineeringDrawing({projectId:'p',revisionId:'r',file:{...file,sha256}},fetcher);assert.equal(await original.text(),dxf);assert.match(url,/revisionId=r/);
  await assert.rejects(fetchEngineeringDrawing({projectId:'p',revisionId:'r',file},fetcher),/摘要/);
  await assert.rejects(fetchEngineeringDrawing({projectId:'p',revisionId:'r',file},async()=>({ok:false,status:403,json:async()=>({message:'没有导出权限'})})),/没有导出权限/);
});
test('cancel terminates the worker and rejects pending responses without reusing them',async()=>{
  let instance;const client=createCadWorkerClient(()=>instance={postMessage(){},terminate(){this.terminated=true;}});
  const pending=client.load({size:10});client.close();await assert.rejects(pending,/取消/);assert.equal(instance.terminated,true);
});
test('engineering DXF uploads validate content in a disposable worker before accepting an attachment',async()=>{
  let closed=false,loaded=false;const original=new File([dxf],'floor.dxf');
  const factory=()=>({load:async file=>{loaded=true;assert.equal(file,original);},close:()=>{closed=true;}});
  assert.equal((await readSetupFile(original,true,{cadReaderFactory:factory})).format,'dxf');assert.ok(loaded&&closed);
  closed=false;await assert.rejects(readSetupFile(original,true,{cadReaderFactory:()=>({load:async()=>{throw Error('DXF 内容损坏');},close:()=>{closed=true;}})}),/内容损坏/);assert.ok(closed);
});
