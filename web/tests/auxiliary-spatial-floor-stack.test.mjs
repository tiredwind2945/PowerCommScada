import test from 'node:test';
import assert from 'node:assert/strict';
import {locationEntry} from '../features/auxiliary/location-model.mjs';
import {authorizeFloorStack,controlBuildingFloors,floorStackEntries} from '../features/auxiliary/spatial/floor-stack.mjs';

const area=(areaId,type,parentAreaId,name,code='')=>({stationId:'s',areaId,type,parentAreaId,name,code,sortOrder:0});
const areas=[area('building','building','','控制楼'),area('basement','floor','building','地下室','B1'),
  area('first','floor','building','一层'),area('room','room','first','值班室'),
  area('second','floor','building','2F'),area('roof','floor','building','屋面')];
function drawing(screenId,areaId,stationId='s'){
  const points=[[0,0],[600,0],[600,300],[0,300]];
  const scene={projectId:'p',screenId,name:'9F · 同名图纸',width:800,height:500,elements:[],cadBackground:{
    schemaVersion:1,sourceFileId:'source',sourceSha256:'a'.repeat(64),sourceName:'floor.pdf',stationId,areaId,
    unitsConfirmed:true,transform:{scale:1,offsetX:100,offsetY:400},plan:{
      bounds:[0,0,600,300],layers:[{name:'pdf:source-v3',count:0},{name:'pdf:wall',count:4}],
      segments:points.map((a,i)=>({layer:'pdf:wall',a,b:points[(i+1)%4]})),polygons:[],texts:[]
    }
  }};
  return {...locationEntry(scene,'7'),scene};
}
const ground=drawing('g','room'),basement=drawing('b','basement'),upper=drawing('u','second');
const entries=[upper,ground,basement];
const options={stationId:'s',scene:ground.scene,entries,areas};
const stack=floorStackEntries(options);

test('floor stack reads only the associated directory hierarchy and orders basements to roof',()=>{
  const result=floorStackEntries({...options,entries:[drawing('r','roof'),...entries]});
  assert.deepEqual(result,[
    {screenId:'b',rowVersion:'7',label:'B1',level:-1},
    {screenId:'g',rowVersion:'7',label:'1F',level:1},
    {screenId:'u',rowVersion:'7',label:'2F',level:2},
    {screenId:'r',rowVersion:'7',label:'屋面',level:null}
  ]);
  assert.deepEqual(floorStackEntries({...options,scene:{...upper.scene,name:'别名'}}),stack);
  assert.deepEqual(floorStackEntries({...options,entries:[upper,basement]}),[]);
  assert.deepEqual(floorStackEntries({...options,entries:[ground]}),[]);
});

test('same titles, files and stations do not combine independent buildings or uncertain drawings',()=>{
  const extra=[area('else','building','','控制楼'),area('foreign','floor','else','2F'),
    area('ambiguous','floor','building','三层','4F'),area('unknown','floor','building','未知层'),
    area('orphan','floor','','六层'),area('cycle','floor','cycle','5F'),
    {...area('cross','floor','building','7F'),stationId:'elsewhere'}];
  const unsupported=drawing('unsupported','second');
  unsupported.scene.cadBackground.plan.segments=[];
  const candidates=['','building','foreign','ambiguous','unknown','orphan','cycle','cross'].map(id=>drawing('test'+id,id));
  candidates.push(unsupported,drawing('other','second','other'),{...upper,overBudget:true},
    {...upper,revisionRowVersion:'7'},{...upper,scene:{...upper.scene,projectId:'elsewhere'}});
  for(const candidate of candidates){
    assert.deepEqual(floorStackEntries({...options,areas:[...areas,...extra],entries:[ground,candidate]}),[],candidate.screenId);
  }
  const missing=drawing('legacy','');
  assert.deepEqual(floorStackEntries({...options,scene:missing.scene,entries:[...entries,missing]}),[]);
});

test('all drawings of a repeated storey stay independent and the eight-layer cap never truncates',()=>{
  const duplicate=[...entries,drawing('repeat','second')];
  assert.deepEqual(floorStackEntries({...options,entries:duplicate}),stack.slice(0,2));
  assert.deepEqual(floorStackEntries({...options,scene:upper.scene,entries:duplicate}),[]);
  const more=Array.from({length:6},(_,i)=>area('f'+i,'floor','building',(i+3)+'F'));
  const all=[...entries,...more.map(item=>drawing(item.areaId,item.areaId))];
  const scope={...options,areas:[...areas,...more]};
  assert.equal(floorStackEntries({...scope,entries:all.slice(0,8)}).length,8);
  assert.deepEqual(floorStackEntries({...scope,entries:all}),[]);
});

const response=id=>({revisionId:'rev',rowVersion:'7',scene:structuredClone(entries.find(e=>e.screenId===id).scene)});
test('every published sheet is re-read including the active one, in two workers preserving result order',async()=>{
  const signal=new AbortController().signal,calls=[];
  let active=0,peak=0;
  const client={get:async(id,published,requestSignal)=>{
    assert.equal(published,true);assert.equal(requestSignal,signal);calls.push(id);
    peak=Math.max(peak,++active);
    if(id==='b')await new Promise(resolve=>setImmediate(resolve));
    active--;
    return response(id);
  }};
  const result=await authorizeFloorStack(stack,client,'rev','s',signal);
  assert.equal(peak,2);
  assert.deepEqual(calls,['b','g','u']);
  assert.deepEqual(result,stack.map(entry=>({...entry,scene:response(entry.screenId).scene})));
  assert.notEqual(result[1].scene,ground.scene);
});

test('a denied, replaced, invalid, or aborted layer fails the entire stack',async()=>{
  const authorize=(get,signal)=>authorizeFloorStack(stack,{get},'rev','s',signal);
  for(const status of [401,403,504]){
    const denied=Object.assign(new Error('不可读取'),{status});
    await assert.rejects(authorize(async id=>{if(id==='g')throw denied;return response(id);}),error=>error===denied);
  }
  for(const change of [
    body=>body.revisionId='new',body=>body.rowVersion='8',body=>body.scene.screenId='other',
    body=>body.scene.cadBackground.stationId='other',body=>body.scene.cadBackground.plan.segments=[]
  ]){
    await assert.rejects(authorize(async id=>{const body=response(id);if(id==='u')change(body);return body;}),/版本|轮廓/);
  }
  const controller=new AbortController();
  await assert.rejects(authorize(async id=>{controller.abort();return response(id);},controller.signal),{name:'AbortError'});
  await assert.rejects(authorize(()=>assert.fail('aborted'),controller.signal),{name:'AbortError'});
});

test('authorization limits total published payload and refuses oversized stacks before requesting',async()=>{
  await assert.rejects(authorizeFloorStack(Array(9).fill(stack[0]),{get:()=>assert.fail('oversize')},'rev','s'),/8 张/);
  const padding='图'.repeat(2*1024*1024);
  await assert.rejects(authorizeFloorStack(stack,{get:async id=>{
    const body=response(id);body.scene.name=padding;return body;
  }},'rev','s'),/16 MiB/);
});

test('revocation or replacement of the active sheet removes it even if a sibling is also denied',async()=>{
  for(const status of [403,0]){
    const calls=[];
    const get=async id=>{
      calls.push(id);
      if(status)throw Object.assign(new Error('拒绝'),{status});
      return {...response(id),rowVersion:'8'};
    };
    await assert.rejects(authorizeFloorStack(stack,{get},'rev','s',undefined,'u'),{invalidCurrent:true});
    assert.deepEqual(calls,['u']);
  }
  const get=async id=>{if(id==='b')throw Object.assign(new Error('拒绝'),{status:403});return response(id);};
  await assert.rejects(authorizeFloorStack(stack,{get},'rev','s',undefined,'g'),e=>e.status===403&&!e.invalidCurrent);
});

test('station cutaway accepts a single control building and carries only versioned floor references',()=>{
  const extra=[area('annex','building','','附楼'),area('other','floor','annex','2F')];
  const floors=controlBuildingFloors([...entries,drawing('other','other')],[...areas,...extra],'s','p');
  assert.deepEqual(floors,stack.map(item=>({...item,building:'area:building'})));
  assert.deepEqual(controlBuildingFloors([ground],areas,'s','p'),[floors[1]]);
  assert.deepEqual(controlBuildingFloors(entries,areas,'s','another'),[]);
  assert.deepEqual(controlBuildingFloors(entries,areas,'another','p'),[]);
  assert.deepEqual(controlBuildingFloors([drawing('legacy','')],areas,'s','p'),[]);
});

test('the station never picks a control building or repeated floor by catalog order',()=>{
  const alt=[area('other','building','','主控楼'),area('upper','floor','other','三层')];
  assert.deepEqual(controlBuildingFloors([...entries,drawing('other','upper')],[...areas,...alt],'s','p'),[]);
  const duplicates=[drawing('dup','second'),...entries];
  assert.deepEqual(controlBuildingFloors(duplicates,areas,'s','p').map(f=>f.label),['B1','1F']);
  for(const blocked of [{overBudget:true},{projectReference:true},{revisionRowVersion:'8'},{screenId:'wrong'}]){
    assert.deepEqual(controlBuildingFloors([{...ground,...blocked}],areas,'s','p'),[]);
  }
});
