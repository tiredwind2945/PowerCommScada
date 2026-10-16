import test from 'node:test';
import assert from 'node:assert/strict';
import {readPendingEquipmentOperation,persistPendingEquipmentOperation,clearPendingEquipmentOperation} from '../features/equipment/pending.mjs';
import {createEquipmentClient} from '../features/equipment/client.mjs';
import {createDirectory,validateDirectory,validId,validVersion,validAttributeValue,compatiblePoints,setAttributeValue,equipmentLocation,bindPoint} from '../features/equipment/model.mjs';
const station={stationId:'station-1',name:'示范站',code:'S1',description:''};
const area={areaId:'bay-1',stationId:'station-1',parentAreaId:'',type:'bay',name:'一号间隔',code:'B1',description:'',sortOrder:-1};
const equipment={equipmentId:'equipment-1',stationId:'station-1',areaId:'bay-1',name:'101断路器',category:'breaker',code:'QF101',description:'',configurationStatus:'ready',attributeDefinitions:[{attributeId:'rated',name:'额定电流',type:'decimal',unit:'A',required:true,precision:2},{attributeId:'operations',name:'操作次数',type:'int64',unit:'次',required:true}],attributeValues:[{attributeId:'rated',value:'9007199254740993.50'},{attributeId:'operations',value:'9223372036854775807'}],slots:[{slotId:'position',name:'位置',allowedPointTypes:['double_point'],unit:'',required:true}],pointBindings:[{bindingId:'binding-1',slotId:'position',pointId:'point-1'}]};
const directory={...createDirectory('project-1'),stations:[station],areas:[area],equipment:[equipment]};
const page={schemaVersion:1,projectId:'project-1',revisionId:'revision-1',rowVersion:'9007199254740993',revisionRowVersion:'9007199254740995',directory};
const receipt={schemaVersion:1,projectId:'project-1',revisionId:'revision-1',operationId:'operation-1',directoryRowVersion:'9007199254740994',revisionRowVersion:'9007199254740996',contentSha256:'a'.repeat(64),replayed:false};
const context={projectId:'project-1',revisionId:'revision-1',csrfToken:'csrf'};
const response=(body,status=200)=>new Response(JSON.stringify(body),{status});

test('manual equipment keeps exact typed values and stable hierarchy identities',()=>{
  assert.deepEqual(validateDirectory(directory),[]);
  assert.equal(validId('i'.repeat(64)),true);assert.equal(validId('i'.repeat(65)),false);assert.equal(validId('id\n'),false);assert.equal(validId('id\r\n'),false);assert.equal(validVersion('1\n'),false);
  assert.equal(validAttributeValue({type:'int64'},'1\n'),false);assert.equal(validAttributeValue({type:'decimal',precision:2},'1.00\n'),false);
  assert.equal(equipmentLocation(directory,equipment),'示范站 / 一号间隔');
  assert.equal(validAttributeValue(equipment.attributeDefinitions[0],'9007199254740993.50'),true);
  assert.equal(validAttributeValue(equipment.attributeDefinitions[0],9007199254740993.5),false);
  assert.equal(validAttributeValue(equipment.attributeDefinitions[0],'1e20'),false);
  assert.equal(validAttributeValue(equipment.attributeDefinitions[0],'-0.00'),false);
  assert.equal(validAttributeValue(equipment.attributeDefinitions[0],'1.001'),false);
  assert.equal(validAttributeValue(equipment.attributeDefinitions[1],'9223372036854775808'),false);
  assert.equal(validAttributeValue({type:'enum',enumOptions:[{key:'normal',label:'普通'}]},'normal'),true);
  assert.equal(validAttributeValue({type:'enum',enumOptions:[{key:'normal',label:'普通'}]},'普通'),false);
  assert.equal(validAttributeValue({type:'date'},'2026-02-30'),false);
  assert.equal(validAttributeValue({type:'date'},'2026-10-13'),true);
  assert.equal(validAttributeValue({type:'datetime'},'2026-10-13T00:00:00.123Z'),true);
  assert.equal(validAttributeValue({type:'datetime'},'2026-10-13T00:00:00Z'),false);
  assert.equal(validAttributeValue({type:'text'},'😀\n记录'),true);
  assert.equal(validAttributeValue({type:'text'},'\u0000'),false);
  const flag={attributeId:'flag',type:'bool'};
  assert.equal(validAttributeValue(flag,false),true);
  assert.equal(validAttributeValue(flag,'false'),false);
  const number={...equipment.attributeDefinitions[0],minimum:'9007199254740993.01',maximum:'9007199254740993.50'};
  assert.equal(validAttributeValue(number,'9007199254740993.00'),false);
  assert.equal(validAttributeValue(number,'9007199254740993.50'),true);
  assert.equal(validAttributeValue(number,'9007199254740993.51'),false);
});

test('rejects cross station, orphan, cycles, duplicate binding and incomplete ready status',()=>{
  for(const mutate of [
    d=>d.areas[0].parentAreaId='missing',
    d=>d.areas[0].parentAreaId='bay-1',
    d=>d.equipment[0].areaId='missing',
    d=>d.equipment[0].attributeValues=[],
    d=>d.equipment[0].pointBindings=[],
    d=>d.equipment.push({...structuredClone(equipment),equipmentId:'equipment-2',code:'QF102'}),
    d=>d.stations.push({...station,stationId:'station-2',code:' s1 '}),
    d=>d.equipment[0].pointBindings[0].nodeId='node-1',
    d=>d.equipment[0].attributeValues[0].value=1,
    d=>d.equipment[0].slots[0].allowedPointTypes=['double_point','double_point'],
    d=>d.equipment[0].attributeDefinitions[0].precision='2'
  ]){const copy=structuredClone(directory);mutate(copy);assert.ok(validateDirectory(copy).length);}
  for(const invalid of [null,{...directory,stations:[null]},{...directory,equipment:[{...equipment,attributeDefinitions:[null]}]}])assert.ok(validateDirectory(invalid).length);
  const deep=structuredClone(directory);deep.areas=[];for(let n=0;n<9;n++)deep.areas.push({...area,areaId:`area-${n}`,parentAreaId:n?`area-${n-1}`:'',code:''});deep.equipment[0].areaId='area-8';assert.ok(validateDirectory(deep).length);
});

test('absence, empty text and false remain distinct; unbinding keeps point identity',()=>{
  const item={...equipment,attributeValues:[]};
  const absent=setAttributeValue(item,'flag',undefined),blank=setAttributeValue(item,'model',''),flag=setAttributeValue(item,'flag',false);
  assert.deepEqual(absent.attributeValues,[]);assert.equal(blank.attributeValues[0].value,'');assert.equal(flag.attributeValues[0].value,false);
  const bound=bindPoint(equipment,'position','point-2');assert.equal(bound.pointBindings[0].bindingId,'binding-1');assert.equal(bound.pointBindings[0].pointId,'point-2');
  assert.deepEqual(bindPoint(equipment,'position','').pointBindings,[]);assert.equal(equipment.pointBindings[0].pointId,'point-1');
  const points=[{id:'p1',type:'double_point',unit:''},{id:'p2',type:'single_point',unit:''},{id:'p3',type:'double_point',unit:'A'}];
  assert.deepEqual(compatiblePoints(equipment.slots[0],points).map(point=>point.id),['p1']);
});

test('draft save carries double CAS, stable operation ID and CSRF, then receipt lookup uses original ID',async()=>{
  const calls=[];const client=createEquipmentClient(context,async(url,options)=>{calls.push({url,options});return response(url.includes('operations')?{...receipt,replayed:true}:options.method==='PUT'?receipt:page);});
  assert.deepEqual((await client.draft()).directory,directory);
  await client.save(directory,page.rowVersion,page.revisionRowVersion,'operation-1');
  const body=JSON.parse(calls[1].options.body);assert.equal(calls[1].options.method,'PUT');assert.equal(calls[1].options.headers['X-CSRF-Token'],'csrf');
  assert.equal(body.expectedDirectoryRowVersion,page.rowVersion);assert.equal(body.expectedRevisionRowVersion,page.revisionRowVersion);assert.equal(body.operationId,'operation-1');assert.deepEqual(body.directory,directory);
  assert.equal(Object.hasOwn(body,'approved'),false);assert.equal(Object.hasOwn(body,'activeRevision'),false);
  const original=await client.operation('operation-1');assert.equal(original.operationId,'operation-1');assert.equal(new URL(calls[2].url,'http://localhost').searchParams.get('operationId'),'operation-1');
});

test('published directory uses server active revision; malformed scope/versions fail closed',async()=>{
  const client=createEquipmentClient(context,async()=>response({...page,revisionId:'published-1'}));assert.equal((await client.published()).revisionId,'published-1');
  for(const invalid of [{...page,projectId:'other'},{...page,revisionId:'other'},{...page,rowVersion:1},{...page,rowVersion:'18446744073709551616'},{...page,directory:{...directory,projectId:'other'}},{...page,directory:{...directory,stations:[null]}}])await assert.rejects(createEquipmentClient(context,async()=>response(invalid)).draft(),{status:502});
  for(const invalid of [{...receipt,operationId:'other'},{...receipt,contentSha256:'z'.repeat(64)},{...receipt,directoryRowVersion:'0'},{...receipt,replayed:'true'},{...receipt,contentSha256:'a'.repeat(64)+'\n'},{...receipt,activeRevisionId:'draft'}])await assert.rejects(createEquipmentClient(context,async()=>response(invalid)).operation('operation-1'),{status:502});
});

test('write response loss remains unknown and never causes automatic retry',async()=>{
  let calls=0;const client=createEquipmentClient(context,async()=>{calls++;throw new Error('lost response');});
  await assert.rejects(client.save(directory,page.rowVersion,page.revisionRowVersion,'operation-1'),{status:0});assert.equal(calls,1);
  for(const status of [401,403,409,404])await assert.rejects(createEquipmentClient(context,async()=>response({message:'denied',code:'EQUIPMENT_CONFLICT'},status)).operation('operation-1'),{status,code:'EQUIPMENT_CONFLICT'});
});

test('binding selector reuses real point catalog with precise large versions and source semantics',async()=>{
  let url;const point={pointId:'point-1',name:'位置',type:'double_point',unit:'',rowVersion:'2',iec104Inputs:[{bindingId:'source-1',channelId:'channel-1',ioa:1,typeId:3,enabled:true}],historyPolicy:null};
  const client=createEquipmentClient(context,async(path)=>{url=path;return response({schemaVersion:'1',projectId:'project-1',revisionId:'revision-1',revisionRowVersion:page.revisionRowVersion,points:[point],nextAfterPointId:null});});
  const result=await client.points();assert.match(url,/\/api\/v1\/draft-points\/list/);assert.equal(result.points[0].type,'double_point');assert.equal(result.points[0].inputs[0].bindingId,'source-1');assert.equal(result.revisionRowVersion,page.revisionRowVersion);
});


test('pending operation references survive editor reset but never store a directory, credentials or another actor scope',()=>{
  const values=new Map(),storage={getItem:key=>values.get(key) ?? null,setItem:(key,value)=>values.set(key,value),removeItem:key=>values.delete(key)};
  const actor={...context,actorUserId:'user-1',directory,password:'sensitive',csrfToken:'secret'};
  assert.equal(persistPendingEquipmentOperation(actor,'operation-1',storage),true);
  assert.deepEqual(readPendingEquipmentOperation(actor,storage),{projectId:context.projectId,revisionId:context.revisionId,actorUserId:'user-1',operationId:'operation-1'});
  const serialized=[...values.values()][0];assert.doesNotMatch(serialized,/sensitive|secret|directory|stations|password|csrf/);
  assert.equal(readPendingEquipmentOperation({...actor,actorUserId:'other'},storage),null);
  assert.equal(readPendingEquipmentOperation({...actor,projectId:'other'},storage),null);
  assert.equal(readPendingEquipmentOperation({...actor,revisionId:'other'},storage),null);
  assert.equal(persistPendingEquipmentOperation(actor,'operation-2',storage),false,'unknown operation cannot be replaced by a new ID');
  clearPendingEquipmentOperation(actor,'operation-2',storage);assert.equal(values.size,1);
  clearPendingEquipmentOperation(actor,'operation-1',storage);assert.equal(values.size,0);
  assert.equal(persistPendingEquipmentOperation(actor,'operation-2',storage),true);
  assert.equal(persistPendingEquipmentOperation(context,'operation-1',storage),false,'actor must come from the authenticated shell');
});

test('failed session storage blocks persistence and corrupt or wrongly scoped references are not trusted',()=>{
  const actor={...context,actorUserId:'user-1'},storage={getItem:()=>{throw new Error('unavailable');},setItem:()=>{throw new Error('unavailable');},removeItem:()=>{throw new Error('unavailable');}};
  assert.equal(readPendingEquipmentOperation(actor,storage),null);assert.equal(persistPendingEquipmentOperation(actor,'operation-1',storage),false);
  for(const value of [{projectId:'other',revisionId:context.revisionId,actorUserId:'user-1',operationId:'operation-1'},{projectId:context.projectId,revisionId:context.revisionId,actorUserId:'user-1',operationId:'operation-1',directory},'{bad']){
    const fake={getItem:()=>typeof value==='string'?value:JSON.stringify(value)};assert.equal(readPendingEquipmentOperation(actor,fake),null);
  }
});

test('published presentation scheme is optional and validated; draft cannot accept presentation metadata',async()=>{
  for(const projectScheme of ['auxiliary','central','forward','custom'])assert.equal((await createEquipmentClient(context,async()=>response({...page,projectScheme})).published()).projectScheme,projectScheme);
  await assert.rejects(createEquipmentClient(context,async()=>response({...page,projectScheme:'guessed'})).published(),{status:502});
  await assert.rejects(createEquipmentClient(context,async()=>response({...page,projectScheme:'auxiliary'})).draft(),{status:502});
});
