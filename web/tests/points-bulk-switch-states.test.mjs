import test from 'node:test';
import assert from 'node:assert/strict';
import {saveSwitchStates} from '../features/points/bulk-switch-states.mjs';

test('批量状态配置采用明确确认的方向并连续核验版本',async()=>{
  let version=8;const saved=[];
  const client={save:async(revision,expected,point)=>{assert.equal(expected,String(version));assert.equal(revision,'draft');saved.push(point);version++;return point;},list:async()=>({revisionRowVersion:String(version)})};
  const points=[{id:'one',type:'single_point',unit:''},{id:'two',type:'single_point',unit:'A'}];
  const result=await saveSwitchStates({client,revisionId:'draft',revisionRowVersion:'8',points,zeroIsOpen:false});
  assert.deepEqual(result,{saved:2,revisionRowVersion:'10'});
  assert.deepEqual(saved.map(p=>[p.stateSemantics.falseText,p.stateSemantics.trueText,p.stateSemantics.origin]),[['合','分','manual'],['合','分','manual']]);
  assert.equal(saved[1].unit,'A');
});

test('拒绝混合类型，未知结果后停止后续写入',async()=>{
  let writes=0;const client={save:async()=>{writes++;throw Error('结果未知');},list:async()=>({revisionRowVersion:'2'})};
  await assert.rejects(()=>saveSwitchStates({client,revisionId:'draft',revisionRowVersion:'1',points:[{id:'p',type:'double_point'},{id:'q',type:'single_point'}],zeroIsOpen:true}),/相同类型/);
  assert.equal(writes,0);
  await assert.rejects(()=>saveSwitchStates({client,revisionId:'draft',revisionRowVersion:'1',points:[{id:'a',type:'single_point'},{id:'b',type:'single_point'}],zeroIsOpen:true}),/0\/2/);
  assert.equal(writes,1);
});

test('双点和枚举点集中保存明确源值，拒绝含糊配置',async()=>{
  let revision=1;const client={save:async(_,version,point)=>{assert.equal(version,String(revision));revision++;return point;},list:async()=>({revisionRowVersion:String(revision)})};
  await saveSwitchStates({client,revisionId:'d',revisionRowVersion:'1',points:[{id:'d',type:'double_point'}],zeroIsOpen:false});
  const actual=[];const enumerated={save:async(_,v,p)=>{actual.push(p.stateSemantics);revision++;return p;},list:async()=>({revisionRowVersion:String(revision)})};
  await saveSwitchStates({client:enumerated,revisionId:'d',revisionRowVersion:'2',points:[{id:'e',type:'enumeration'}],openValue:'11',closedValue:'22'});
  assert.deepEqual(actual[0],{schemaVersion:2,openValue:'11',closedValue:'22',origin:'manual'});
  await assert.rejects(()=>saveSwitchStates({client:enumerated,revisionId:'d',revisionRowVersion:'3',points:[{id:'e',type:'enumeration'}],openValue:'11',closedValue:'11'}),/不同/);
});
