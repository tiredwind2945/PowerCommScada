import test from 'node:test';
import assert from 'node:assert/strict';
import {equipmentConfigurationState,equipmentFilterState,filteredEquipmentSelection,saveEquipmentAndLocation} from '../workspaces/engineering/auxiliary-equipment-workspace.mjs';
const device={equipmentId:'a',configurationStatus:'ready',slots:[{slotId:'s',required:true}],pointBindings:[{slotId:'s',pointId:'p'}],attributeDefinitions:[],attributeValues:[]};
test('complete requires verified basic configuration and map placement; missing input stays pending even when mapped',()=>{
 const scope={locationsKnown:true,locatedIds:['a']};
 assert.equal(equipmentConfigurationState(device,scope).kind,'ready');
 assert.equal(equipmentConfigurationState({...device,pointBindings:[]},scope).kind,'pending');
 assert.equal(equipmentConfigurationState({...device,configurationStatus:'pending'},scope).kind,'pending');
 assert.equal(equipmentConfigurationState({...device,attributeDefinitions:[{attributeId:'voltage',required:true}]},scope).kind,'pending');
 assert.equal(equipmentConfigurationState(device,{locationsKnown:true}).label,'待定位');
 assert.equal(device.configurationStatus,'ready','derived placement status must not rewrite basic verification');
});
test('unknown placement cannot show a complete status, including stale located IDs',()=>{
 for(const scope of [{},{locationsKnown:false,locatedIds:['a']}]){
  assert.equal(equipmentConfigurationState(device,scope).kind,'unknown');
  assert.equal(equipmentConfigurationState(device,scope).label,'定位待核验');
 }
});
test('location transaction receives the exact confirmed directory revision, including wide versions',async()=>{
 const calls=[];const result=await saveEquipmentAndLocation({equipmentDirty:true,locationDirty:true,saveEquipment:async()=>{calls.push('equipment');return {revisionRowVersion:'9007199254740995'};},saveLocation:async version=>{calls.push(version);return {revisionRowVersion:'9007199254740996'};}});
 assert.deepEqual(calls,['equipment','9007199254740995']);assert.deepEqual(result,{equipmentSaved:true,locationSaved:true});
});
test('unconfirmed equipment result never submits positions',async()=>{
 let locations=0;const result=await saveEquipmentAndLocation({equipmentDirty:true,locationDirty:true,saveEquipment:async()=>undefined,saveLocation:async()=>{locations++;}});assert.equal(locations,0);assert.deepEqual(result,{equipmentSaved:false,locationSaved:false});
});
test('location conflict preserves confirmed equipment without retrying either write',async()=>{
 let devices=0,locations=0;const result=await saveEquipmentAndLocation({equipmentDirty:true,locationDirty:true,saveEquipment:async()=>{devices++;return {revisionRowVersion:'12'};},saveLocation:async()=>{locations++;return undefined;}});assert.equal(devices,1);assert.equal(locations,1);assert.deepEqual(result,{equipmentSaved:true,locationSaved:false});
});
test('position-only save does not rewrite the directory',async()=>{
 let devices=0;const result=await saveEquipmentAndLocation({equipmentDirty:false,locationDirty:true,saveEquipment:async()=>{devices++;},saveLocation:async()=>({revisionRowVersion:'13'})});assert.equal(devices,0);assert.equal(result.locationSaved,true);
});

const filterDirectory={stations:[{stationId:'station',name:'本站'}],areas:[{areaId:'room',name:'控制室'}],equipment:[
 {...device,equipmentId:'a',stationId:'station',areaId:'room',name:'空调甲',category:'environment'},
 {...device,equipmentId:'b',stationId:'station',areaId:'',name:'空调乙',category:'environment',configurationStatus:'pending'},
 {...device,equipmentId:'c',stationId:'station',areaId:'room',name:'灯光甲',category:'lighting'},
 {...device,equipmentId:'d',stationId:'station',areaId:'room',name:'灯光乙',category:'lighting',configurationStatus:'pending'}
]};
test('unplaced is included in pending; room assignment does not prove map placement',()=>{
 const scope={locatedIds:['a','b'],locationsKnown:true};
 const pending=equipmentFilterState(filterDirectory,{...scope,filter:'pending'}),unplaced=equipmentFilterState(filterDirectory,{...scope,filter:'unplaced'});
 assert.deepEqual(pending.items.map(d=>d.equipmentId),['b','c','d']);
 assert.deepEqual(unplaced.items.map(d=>d.equipmentId),['c','d']);
 assert.deepEqual(unplaced.counts,{all:4,pending:3,unplaced:2});
 assert.equal(unplaced.items.some(d=>d.equipmentId==='b'),false,'a mapped device without a room is still located');
});
test('an entirely unplaced directory has no complete devices and identical all/pending/unplaced sets',()=>{
 const scope={locationsKnown:true,locatedIds:[]};
 for(const filter of ['all','pending','unplaced']){
  const state=equipmentFilterState(filterDirectory,{...scope,filter});
  assert.deepEqual(state.counts,{all:4,pending:4,unplaced:4});
  assert.equal(state.items.length,4);
  assert.ok(state.items.every(d=>equipmentConfigurationState(d,scope).kind==='pending'));
 }
});
test('every filter count uses the same search and subsystem scope as its list',()=>{
 const state=equipmentFilterState(filterDirectory,{query:'控制室',module:'environment',filter:'all',locationsKnown:true,locatedIds:['a','b']});
 assert.deepEqual(state.items.map(d=>d.equipmentId),['a']);assert.deepEqual(state.counts,{all:1,pending:0,unplaced:0});
 const empty=equipmentFilterState(filterDirectory,{query:'不存在',filter:'pending',locationsKnown:true});
 assert.deepEqual(empty.counts,{all:0,pending:0,unplaced:0});assert.equal(empty.emptyMessage,'当前搜索或子模块下没有设备');
});
test('unknown location evidence is not a zero unplaced count or proof that all devices are mapped',()=>{
 const state=equipmentFilterState(filterDirectory,{filter:'unplaced',locationsKnown:false});
 assert.equal(state.counts.unplaced,null);assert.equal(state.counts.pending,null);assert.deepEqual(state.items,[]);assert.equal(state.emptyMessage,'设备位置尚未核验');
 const pending=equipmentFilterState(filterDirectory,{filter:'pending',locationsKnown:false});
 assert.deepEqual(pending.items.map(d=>d.equipmentId),['b','d'],'already known basic omissions remain pending');
 const unresolved=equipmentFilterState({...filterDirectory,equipment:[filterDirectory.equipment[0]]},{filter:'pending'});
 assert.equal(unresolved.emptyMessage,'设备位置尚未核验，暂无法确认待配置设备');
});
test('filtered selection remains inside the result and clears obsolete details for an empty subset',()=>{
 const pending=equipmentFilterState(filterDirectory,{filter:'pending'}).items;
 assert.equal(filteredEquipmentSelection(pending,'a'),'b');
 assert.equal(filteredEquipmentSelection(pending,'d'),'d');
 assert.equal(filteredEquipmentSelection([],'a'),'');
 const empty=equipmentFilterState({...filterDirectory,equipment:[filterDirectory.equipment[0]]},{filter:'pending',locationsKnown:true,locatedIds:['a']});
 assert.equal(empty.emptyMessage,'当前范围没有待配置设备');assert.equal(filteredEquipmentSelection(empty.items,'a'),'');
});

test('automatic PDF positions stay pending until manual confirmation and are distinct from unplaced',()=>{
 const d={equipmentId:'pdf-device',configurationStatus:'ready',slots:[],pointBindings:[],attributeDefinitions:[],attributeValues:[],name:'TT09',stationId:'station',category:'environment'};
 const scope={locatedIds:['pdf-device'],provisionalIds:['pdf-device'],locationsKnown:true};
 assert.equal(equipmentConfigurationState(d,scope).label,'位置待复核');
 const result=equipmentFilterState({equipment:[d],stations:[],areas:[]},scope);
 assert.equal(result.counts.pending,1);assert.equal(result.counts.unplaced,0);
 assert.equal(equipmentConfigurationState(d,{...scope,provisionalIds:[]}).kind,'ready');
});
