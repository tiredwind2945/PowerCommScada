import test from 'node:test';
import assert from 'node:assert/strict';
import {createLocalForwardClient} from '../features/project/local-forward-client.mjs';
const empty={schemaVersion:1,channels:[],points:[],destinations:[],mappings:[]};
const current={schemaVersion:1,ok:true,generation:'1',sha256:'a'.repeat(64),configuration:empty};
const response=(value,status=200)=>new Response(JSON.stringify(value),{status,headers:{'Content-Type':'application/json'}});
test('reads current configuration and preserves the fixed same-origin session',async()=>{
  let input;const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url,options)=>{input={url,options};return response(current);}});
  assert.equal((await client.read()).generation,'1');assert.equal(input.url,'/api/forward-local/v1/configuration');assert.equal(input.options.credentials,'same-origin');
});
test('apply uses one request, the current generation and CSRF',async()=>{
  const calls=[];const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url,options)=>{calls.push({url,options});return response({schemaVersion:1,ok:true,code:'OK'});}});
  await client.apply(empty,'1');assert.equal(calls.length,1);assert.equal(calls[0].options.headers['X-CSRF-Token'],'csrf');assert.equal(JSON.parse(calls[0].options.body).expectedGeneration,'1');
});
test('starting save waits for the same generation runtime status',async()=>{
  const calls=[];const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url)=>{calls.push(url);return response(url.endsWith('/apply')?{schemaVersion:1,ok:true,generation:'2',runtimeState:'starting'}:{schemaVersion:1,ok:true,generation:'2',runtimeState:'degraded'});}});
  const result=await client.apply(empty,'1');assert.equal(result.runtimeState,'degraded');assert.deepEqual(calls,['/api/forward-local/v1/apply','/api/forward-local/v1/status']);
});
test('a different generation is not treated as the saved runtime',async()=>{
  const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url)=>response(url.endsWith('/apply')?{schemaVersion:1,ok:true,generation:'2',runtimeState:'starting'}:{schemaVersion:1,ok:true,generation:'3',runtimeState:'running'})});
  assert.equal((await client.apply(empty,'1')).runtimeState,'unknown');
});
test('starting status must keep the saved digest as well as the generation',async()=>{
  const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url)=>response(url.endsWith('/apply')
    ?{schemaVersion:1,ok:true,generation:'2',sha256:'a'.repeat(64),runtimeState:'starting'}
    :{schemaVersion:1,ok:true,generation:'2',sha256:'b'.repeat(64),runtimeState:'running'})});
  assert.equal((await client.apply(empty,'1')).runtimeState,'unknown');
});
test('failed runtime status after a committed save is surfaced as saved',async()=>{
  const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url)=>url.endsWith('/apply')?response({schemaVersion:1,ok:true,generation:'2',runtimeState:'starting'}):response({code:'SAVED_NOT_RUNNING',configurationSaved:true,runtimeState:'error',detail:'启动失败'},503)});
  await assert.rejects(client.apply(empty,'1'),error=>error.saved&&error.message==='启动失败');
});
test('unresponsive runtime status unlocks as unknown without repeating the save',async()=>{
  const calls=[];const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url,{signal})=>{calls.push(url);if(url.endsWith('/apply'))return response({schemaVersion:1,ok:true,generation:'2',runtimeState:'starting'});return new Promise((_,reject)=>signal.addEventListener('abort',()=>reject(new DOMException('aborted','AbortError')),{once:true}));}});
  const result=await client.apply(empty,'1');assert.equal(result.runtimeState,'unknown');assert.deepEqual(calls,['/api/forward-local/v1/apply','/api/forward-local/v1/status']);
});
test('lost response is checked by reading, never retried',async()=>{
  const calls=[];const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url)=>{calls.push(url);if(url.endsWith('/apply'))throw new TypeError('lost');return url.endsWith('/status')?response({schemaVersion:1,ok:true,generation:'1',sha256:'a'.repeat(64),runtimeState:'running'}):response(current);}});
  assert.equal((await client.apply(empty,'0')).code,'RECOVERED');assert.deepEqual(calls,['/api/forward-local/v1/apply','/api/forward-local/v1/configuration','/api/forward-local/v1/status']);
});
test('unmatched unknown result remains unknown',async()=>{
  const changed={...empty,channels:[{id:'c1'}]};const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url)=>{if(url.endsWith('/apply'))throw new TypeError('lost');return response(current);}});
  await assert.rejects(client.apply(changed,'0'),error=>error.unknown&&error.code==='SAVE_UNKNOWN');
});
test('saved but failed start and generation conflict are not retried',async()=>{
  for(const status of [503,409]){let calls=0;const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async()=>{calls++;return response({code:'FAILED',configurationSaved:status===503},status);}});
    await assert.rejects(client.apply(empty,'1'),error=>error.status===status&&error.saved===(status===503));assert.equal(calls,1);}
});
test('a saved unknown activation checks the exact generation and digest without resubmitting',async()=>{
  const calls=[];const hash='b'.repeat(64);
  const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url)=>{calls.push(url);return url.endsWith('/apply')
    ?response({code:'RESPONSE_UNKNOWN',configurationSaved:true,generation:'2',sha256:hash},503)
    :response({schemaVersion:1,ok:true,generation:'2',sha256:hash,runtimeState:'degraded'});}});
  const result=await client.apply(empty,'1');assert.equal(result.runtimeState,'degraded');assert.equal(result.code,'RECOVERED');
  assert.deepEqual(calls,['/api/forward-local/v1/apply','/api/forward-local/v1/status']);
});
test('a different runtime digest or an unreadable status stays unknown',async()=>{
  for(const statusBody of [{schemaVersion:1,ok:true,generation:'2',sha256:'c'.repeat(64),runtimeState:'running'},null]){
    const calls=[];const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url)=>{calls.push(url);
      if(url.endsWith('/apply'))return response({code:'RESPONSE_UNKNOWN',configurationSaved:true,generation:'2',sha256:'b'.repeat(64)},503);
      if(statusBody)return response(statusBody);throw new TypeError('offline');}});
    assert.equal((await client.apply(empty,'1')).runtimeState,'unknown');assert.equal(calls.filter(x=>x.endsWith('/apply')).length,1);
  }
});
test('a saved unknown result without verifiable identity is never called not running',async()=>{
  const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async()=>response({code:'RESPONSE_UNKNOWN',configurationSaved:true},503)});
  await assert.rejects(client.apply(empty,'1'),error=>error.saved&&error.unknown);
});
test('a confirmed failed activation stays a failure',async()=>{
  const hash='b'.repeat(64);const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url)=>url.endsWith('/apply')
    ?response({code:'RESPONSE_UNKNOWN',configurationSaved:true,generation:'2',sha256:hash},503)
    :response({code:'SAVED_NOT_RUNNING',configurationSaved:true,generation:'2',sha256:hash,runtimeState:'error',detail:'启动失败'},503)});
  await assert.rejects(client.apply(empty,'1'),error=>error.saved&&error.message==='启动失败');
});
test('unknown restored activation is checked without repeating the restore',async()=>{
  const calls=[];const hash='b'.repeat(64);const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url)=>{calls.push(url);
    return url.endsWith('/backup/restore')?response({code:'RESPONSE_UNKNOWN',configurationSaved:true,generation:'2',sha256:hash},503)
      :response({schemaVersion:1,ok:true,generation:'2',sha256:hash,runtimeState:'running'});}});
  const result=await client.restoreBackup(new Blob(['zip']),'1',empty);assert.equal(result.runtimeState,'running');
  assert.deepEqual(calls,['/api/forward-local/v1/backup/restore','/api/forward-local/v1/status']);
});

test('invalid successful response is resolved by reading, never resubmitted',async()=>{
  const calls=[];const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url)=>{calls.push(url);if(url.endsWith('/apply'))return new Response('invalid',{status:200});return url.endsWith('/status')?response({schemaVersion:1,ok:true,generation:'1',sha256:'a'.repeat(64),runtimeState:'running'}):response(current);}});
  assert.equal((await client.apply(empty,'0')).code,'RECOVERED');assert.deepEqual(calls,['/api/forward-local/v1/apply','/api/forward-local/v1/configuration','/api/forward-local/v1/status']);
});
test('ambiguous restore is reconciled by reading and is never submitted twice',async()=>{
  const calls=[];const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url)=>{calls.push(url);if(url.endsWith('/backup/restore'))throw new TypeError('lost');return response(current);}});
  const result=await client.restoreBackup(new Blob(['zip']),'0',empty);assert.equal(result.code,'RECOVERED');
  assert.deepEqual(calls,['/api/forward-local/v1/backup/restore','/api/forward-local/v1/configuration']);
});

 test('busy read-only checks recover the same save without dispatching again',async()=>{
  const calls=[];let reads=0,notices=0;const client=createLocalForwardClient({csrfToken:'csrf',recoveryDelays:[0,0],onRecovery:()=>notices++,fetchImpl:async url=>{calls.push(url);if(url.endsWith('/apply'))throw new TypeError('lost');if(url.endsWith('/configuration'))return ++reads<3?response({code:'WORKER_BUSY'},503):response(current);return response({schemaVersion:1,ok:true,generation:'1',sha256:'a'.repeat(64),runtimeState:'running'});}});
  const result=await client.apply(empty,'0');assert.equal(result.code,'RECOVERED');assert.equal(result.runtimeState,'running');assert.equal(notices,1);assert.equal(reads,3);assert.equal(calls.filter(x=>x.endsWith('/apply')).length,1);
});
 test('recovery never accepts a different generation',async()=>{
  const client=createLocalForwardClient({csrfToken:'csrf',recoveryDelays:[],fetchImpl:async url=>url.endsWith('/apply')?Promise.reject(new TypeError('lost')):response({...current,generation:'3'})});
  await assert.rejects(client.apply(empty,'0'),e=>e.code==='SAVE_UNKNOWN'&&e.unknown);
});
 test('recovery stops on permission denial',async()=>{
  const calls=[];const client=createLocalForwardClient({csrfToken:'csrf',recoveryDelays:[0,0],fetchImpl:async url=>{calls.push(url);return url.endsWith('/apply')?Promise.reject(new TypeError('lost')):response({code:'FORBIDDEN'},403);}});
  await assert.rejects(client.apply(empty,'0'),e=>e.status===403);assert.equal(calls.length,2);
});
test('gateway timeout checks the original save without re-dispatching',async()=>{
 const calls=[];const client=createLocalForwardClient({csrfToken:'csrf',recoveryDelays:[],fetchImpl:async url=>{calls.push(url);if(url.endsWith('/apply'))return new Response('<html>timeout</html>',{status:504});if(url.endsWith('/configuration'))return response(current);return response({schemaVersion:1,ok:true,generation:'1',sha256:'a'.repeat(64),runtimeState:'running'});}});
 const result=await client.apply(empty,'0');assert.equal(result.runtimeState,'running');assert.equal(result.code,'RECOVERED');assert.equal(calls.filter(url=>url.endsWith('/apply')).length,1);
});
test('invalid read evidence is retried and does not hide an unknown write',async()=>{
 let reads=0;const client=createLocalForwardClient({csrfToken:'csrf',recoveryDelays:[0],fetchImpl:async url=>{if(url.endsWith('/apply'))throw new TypeError('lost');if(url.endsWith('/configuration'))return ++reads===1?response({schemaVersion:1,ok:true,generation:'bad'}):response(current);return response({schemaVersion:1,ok:true,generation:'1',sha256:'a'.repeat(64),runtimeState:'degraded'});}});
 const result=await client.apply(empty,'0');assert.equal(result.runtimeState,'degraded');assert.equal(reads,2);
});

test('backup summary and uncertain restore use digest and directory rather than full point arrays', async()=>{
  const calls=[], sha256='f'.repeat(64);
  const result={schemaVersion:1,ok:true,sha256,counts:{channels:1,points:200000,destinations:1,mappings:200000},
    channels:[{name:'source',address:'127.0.0.1',port:102}],destinations:[{name:'target',address:'127.0.0.1',port:2404}]};
  const directory={schemaVersion:1,ok:true,sha256,generation:'2',configuration:{schemaVersion:1,channels:[],destinations:[],pointCounts:{},mappingCounts:{}}};
  const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async(url,options)=>{
    calls.push(url);
    if(url.endsWith('/backup/preview')){
      assert.equal(options.headers['X-Forward-Backup-Preview'],'summary');
      return response(result);
    }
    if(url.endsWith('/backup/restore'))throw new TypeError('lost');
    assert.match(url,/\/directory$/);
    return response(directory);
  }});
  const backup=new Blob(['zip']),preview=await client.previewBackup(backup);
  assert.equal(preview.counts.points,200000);
  assert.equal((await client.restoreBackup(backup,'1',preview)).code,'RECOVERED');
  assert.equal(calls.length,3);
});

test('a different restore receipt digest is not reported as success',async()=>{
  const client=createLocalForwardClient({csrfToken:'csrf',fetchImpl:async()=>response({schemaVersion:1,ok:true,
    generation:'2',sha256:'c'.repeat(64),runtimeState:'running',configurationSaved:true})});
  await assert.rejects(client.restoreBackup(new Blob(['zip']),'1',{sha256:'b'.repeat(64)}),error=>error.code==='RESTORE_DIGEST_MISMATCH');
});
