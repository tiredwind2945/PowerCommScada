import test from 'node:test';
import assert from 'node:assert/strict';
import {equipmentBindingState,equipmentPositionState,equipmentRoom,equipmentFilterState,filteredEquipmentSelection,nextPendingEquipment,saveEquipmentAndLocation} from '../workspaces/engineering/auxiliary-equipment-workspace.mjs';
const device={equipmentId:'a',configurationStatus:'ready',slots:[{slotId:'s',required:true}],pointBindings:[{slotId:'s',pointId:'p'}],attributeDefinitions:[],attributeValues:[]};
const positionEvidence=(located=[],provisional=[],locationsKnown=true)=>({
 locatedIds:new Set(located),provisionalIds:new Set(provisional),locationsKnown
});
const partial={...device,slots:[...device.slots,{slotId:'s2',required:true}]};
test('binding progress follows actual bindings and calls out missing required roles',()=>{
 assert.equal(equipmentBindingState({...device,areaId:'',configurationStatus:'pending'}).label,'已绑点');
 assert.equal(equipmentBindingState({...device,pointBindings:[]}).label,'未绑点');
 assert.equal(equipmentBindingState(partial).label,'部分绑点');
 assert.equal(equipmentBindingState(partial).summary,'已绑 1/2 · 缺 1 个必需测点');
 assert.equal(equipmentBindingState({...partial,slots:[...device.slots,{slotId:'s2',required:false}]}).summary,'已绑 1/2');
});
test('position status follows only the current map including unknown and provisional positions',()=>{
 const unbound={...device,pointBindings:[],configurationStatus:'pending',areaId:''};
 assert.equal(equipmentPositionState(unbound,positionEvidence(['a'])).label,'已定位');
 assert.equal(equipmentPositionState(device,positionEvidence([],['a'])).label,'未定位');
 assert.equal(equipmentPositionState(unbound,positionEvidence(['a'],['a'])).label,'位置待复核');
 assert.equal(equipmentPositionState(device,positionEvidence(['a'],['a'],false)).label,'位置待核验');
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

const filterDirectory={stations:[{stationId:'station',name:'本站'}],areas:[
 {areaId:'room',stationId:'station',name:'控制室'},{areaId:'foreign',stationId:'other',name:'其他站房间'}
],equipment:[
 {...device,equipmentId:'a',stationId:'station',areaId:'room',name:'空调甲',category:'environment'},
 {...partial,equipmentId:'b',stationId:'station',areaId:'',name:'空调乙',category:'environment',configurationStatus:'pending'},
 {...device,equipmentId:'c',stationId:'station',areaId:'room',name:'灯光甲',category:'lighting',pointBindings:[]},
 {...device,equipmentId:'d',stationId:'station',areaId:'foreign',name:'灯光乙',category:'lighting',pointBindings:[]},
]};
const ids=result=>result.items.map(d=>d.equipmentId);
test('binding and room filters use separate facts even with partial bindings or provisional positions',()=>{
 const scope=positionEvidence(['b','c'],['a','b']);
 const expected={all:4,bound:2,unbound:2,assigned:2,unassigned:2,unplaced:2,provisional:1};
 for(const [filter,items] of [['bound',['a','b']],['unbound',['c','d']],['assigned',['a','c']],['unassigned',['b','d']]]){
  const result=equipmentFilterState(filterDirectory,{...scope,filter});
  assert.deepEqual(ids(result),items);
  assert.deepEqual(result.counts,expected);
 }
});
test('search and subsystem filter counts and lists share their scope',()=>{
 const state=equipmentFilterState(filterDirectory,{query:'控制室',module:'environment',filter:'bound',...positionEvidence()});
 assert.deepEqual(ids(state),['a']);
 assert.deepEqual(state.counts,{all:1,bound:1,unbound:0,assigned:1,unassigned:0,unplaced:1,provisional:0});
 const empty=equipmentFilterState(filterDirectory,{query:'不存在',filter:'unbound',...positionEvidence()});
 assert.deepEqual(empty.counts,{all:0,bound:0,unbound:0,assigned:0,unassigned:0,unplaced:0,provisional:0});
 assert.equal(empty.emptyMessage,'当前搜索或子模块下没有设备');
});
test('an unavailable map leaves its progress unknown with room and binding filters still usable',()=>{
 const scope=positionEvidence(['b'],['b'],false);
 const state=equipmentFilterState(filterDirectory,{...scope,filter:'unassigned'});
 assert.deepEqual(ids(state),['b','d']);
 assert.deepEqual(state.counts,{all:4,bound:2,unbound:2,assigned:2,unassigned:2,unplaced:null,provisional:null});
 assert.deepEqual(ids(equipmentFilterState(filterDirectory,{...scope,filter:'bound'})),['a','b']);
});
test('filtering updates the selection and clears details for an empty subset',()=>{
 const unbound=equipmentFilterState(filterDirectory,{filter:'unbound'}).items;
 assert.equal(filteredEquipmentSelection(unbound,'a'),'c');
 assert.equal(filteredEquipmentSelection(unbound,'d'),'d');
 const directory={...filterDirectory,equipment:[filterDirectory.equipment[0]]};
 const empty=equipmentFilterState(directory,{filter:'unbound'});
 assert.equal(empty.emptyMessage,'当前范围没有未绑点的设备');
 assert.equal(filteredEquipmentSelection(empty.items,'a'),'');
 assert.equal(equipmentFilterState(directory,{filter:'unassigned'}).emptyMessage,'当前范围没有未分配房间的设备');
});
test('a confirmed room moves the device between filters and advances to the next unassigned device',()=>{
 const {equipment}=filterDirectory;
 const waiting=item=>!equipmentRoom(filterDirectory,item);
 const confirm=id=>({...filterDirectory,equipment:equipment.map(item=>item.equipmentId===id?{...item,areaId:'room'}:item)});
 const confirmed=confirm('b');
 const assigned=equipmentFilterState(confirmed,{filter:'assigned'}),unassigned=equipmentFilterState(confirmed,{filter:'unassigned'});
 assert.deepEqual(ids(assigned),['a','b','c']);
 assert.deepEqual(ids(unassigned),['d']);
 assert.equal(assigned.counts.assigned,3);
 assert.equal(unassigned.counts.unassigned,1);
 assert.equal(nextPendingEquipment(confirmed.equipment,'b',waiting),'d');
 assert.equal(nextPendingEquipment(confirm('d').equipment,'d',waiting),'b');
 assert.equal(nextPendingEquipment([...assigned.items,{...unassigned.items[0],areaId:'room'}],'d',waiting),'');
});
test('binding advances to another unbound device and stops when there are none',()=>{
 const {equipment}=filterDirectory;
 const unboundAfterBinding=id=>item=>item.equipmentId!==id&&!item.pointBindings.length;
 assert.equal(nextPendingEquipment(equipment,'c',unboundAfterBinding('c')),'d');
 assert.equal(nextPendingEquipment(equipment,'d',unboundAfterBinding('d')),'c');
 assert.equal(nextPendingEquipment(equipment.slice(0,3),'c',unboundAfterBinding('c')),'');
});
