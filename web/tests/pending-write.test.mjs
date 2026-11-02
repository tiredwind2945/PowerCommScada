import test from 'node:test';
import assert from 'node:assert/strict';
import {rememberPendingWrite,clearPendingWrite,readPendingWrite,migrateLegacyPending,withPendingWriteLock,stateMappingDigest,unknownWriteStatus} from '../features/project/pending-write.mjs';
import {createSetupClient} from '../features/project/setup-client.mjs';
function memory(){const data=new Map();return {getItem:key=>data.get(key)??null,setItem:(key,value)=>data.set(key,value),removeItem:key=>data.delete(key)};}
test('核查记录先持久化，再允许发送；拒绝不可用或无效存储',()=>{
 const storage=memory(),intent={pointId:'p',oldVersion:'3',stateSemantics:{falseText:'0',trueText:'1'}};let sent=false;
 rememberPendingWrite('write',intent,storage);sent=true;assert.equal(sent,true);assert.deepEqual(JSON.parse(storage.getItem('write')),intent);
 clearPendingWrite('write',intent,storage,null);assert.equal(storage.getItem('write'),null);
 for(const broken of [null,{setItem(){throw Error();}},{setItem(){},getItem(){return null;}}]) {let sent=false;try{rememberPendingWrite('write',intent,broken);sent=true;}catch{}assert.equal(sent,false);}
});
test('保留预置操作号，408 和任意 5xx 只核查原操作，不重发保存',async()=>{
 for(const status of [408,500,501,502,503,504,505,599]){
  const calls=[];const client=createSetupClient({projectId:'p',makeId:()=>{throw Error('must use given id');},fetchImpl:async(url,options)=>{
   calls.push({url,options});if(url.includes('/operation?'))return new Response(JSON.stringify({schemaVersion:'1',projectId:'p',revisionId:'r',operationId:'op-original',action:'save',setupRowVersion:'2',revisionRowVersion:'2'}),{status:200});
   return new Response(JSON.stringify({message:'unavailable'}),{status});
  }});
  const result=await client.save({operationId:'op-original',revisionId:'r',expectedRevisionRowVersion:'1',expectedSetupRowVersion:'1',setup:{}});
  assert.equal(result.operationId,'op-original');assert.equal(calls.length,2);assert.equal(JSON.parse(calls[0].options.body).operationId,'op-original');assert.match(calls[1].url,/operationId=op-original/);
  assert.equal(unknownWriteStatus({status}),true);
 }
});
test('异常缺少可确认 HTTP 状态时同样视为未知',()=>assert.equal(unknownWriteStatus(new Error('unexpected')),true));
test('清理存储失败保持闭锁，不能假定记录已清除',()=>{
 assert.throws(()=>clearPendingWrite('write',{id:1},{removeItem(){throw Error();},getItem(){return '{}';}},null),/无法清除/);
});

test('旧会话记录可读且不可覆盖其他标签的记录',()=>{
 const local=memory(),legacy=memory(),old={pointId:'p',oldVersion:'1'};legacy.setItem('k',JSON.stringify(old));
 assert.deepEqual(readPendingWrite('k',local,legacy),old);rememberPendingWrite('k',{pointId:'q'},local);
 assert.throws(()=>readPendingWrite('k',local,legacy),/多条/);assert.throws(()=>clearPendingWrite('k',old,local,legacy),/变化/);
 assert.notEqual(local.getItem('k'),null);assert.notEqual(legacy.getItem('k'),null);
});
test('跨标签竞争时仅持锁者可发送；不支持锁则拒绝写入',async()=>{
 let held=false,sent=0,release;const locks={request:async(_key,_options,fn)=>{if(held)return fn(null);held=true;try{return await fn({});}finally{held=false;}}};
 const first=withPendingWriteLock('project',async()=>{sent++;await new Promise(resolve=>release=resolve);},locks);
 await assert.rejects(withPendingWriteLock('project',async()=>{sent++;},locks),/另一标签/);assert.equal(sent,1);release();await first;
 await assert.rejects(withPendingWriteLock('project',()=>{sent++;},null),/不支持跨标签/);assert.equal(sent,1);
});
test('默认映射只保存摘要并可核对变化',async()=>{
 const base={schemaVersion:1,falseText:'正常',trueText:'故障',origin:'default',ruleVersion:'1',category:'fault'};
 const hash=await stateMappingDigest(base);assert.match(hash,/^[0-9a-f]{64}$/);assert.notEqual(hash,await stateMappingDigest({...base,trueText:'异常'}));
});

test('旧会话记录迁移为本地摘要后可跨会话读取',async()=>{
 const local=memory(),legacy=memory(),mapping={schemaVersion:1,falseText:'正常',trueText:'故障',origin:'default',ruleVersion:'1',category:'fault'};
 legacy.setItem('k',JSON.stringify({pointId:'p',oldVersion:'2',pointName:'敏感点名',stateSemantics:mapping}));
 const migrated=await migrateLegacyPending('k',async old=>({pointId:old.pointId,oldVersion:old.oldVersion,stateDigest:await stateMappingDigest(old.stateSemantics)}),local,legacy);
 assert.equal(legacy.getItem('k'),null);assert.deepEqual(readPendingWrite('k',local,memory()),migrated);assert.doesNotMatch(local.getItem('k'),/敏感点名|正常|故障/);
});

test('损坏或空的待核查记录不能当作不存在',()=>{
 const local=memory();local.setItem('k','null');assert.throws(()=>readPendingWrite('k',local,memory()),/无法读取/);assert.notEqual(local.getItem('k'),null);
});
