import test from 'node:test';
import assert from 'node:assert/strict';
import {defaultWorkspace} from '../app/default-entry.mjs';
const registry={hostKind:'scada'};
const context={modules:['configuration','monitoring'],workspaces:[{id:'engineering',entryPath:'/engineering'},{id:'ops',entryPath:'/ops'}]};
const transport=projects=>async()=>({ok:true,json:async()=>({schemaVersion:'1',projects,nextAfterProjectId:null})});
test('published single project opens ops; unpublished and ambiguous stay in configuration',async()=>{
 for (const business of ['forward','central']) {
  assert.equal((await defaultWorkspace(registry,context,business,transport([{activeRevisionId:'r1'}]))).id,'ops');
  for(const projects of [[],[{activeRevisionId:null}],[{activeRevisionId:'r1'},{activeRevisionId:'r2'}]]) assert.equal((await defaultWorkspace(registry,context,business,transport(projects))).id,'engineering');
 }
});
test('default entry never grants a missing workspace',async()=>{
 const restricted={...context,workspaces:context.workspaces.slice(0,1)};
 assert.equal((await defaultWorkspace(registry,restricted,'forward',()=>{throw Error('must not query');})).id,'engineering');
});

test('local forward entry reads its SQLite configuration and does not request projects',async()=>{
 const calls=[];const local=async(path,options)=>{calls.push({path,options});return new Response(JSON.stringify({schemaVersion:1,ok:true,generation:'0',sha256:'a'.repeat(64),configuration:{schemaVersion:1,channels:[],points:[],destinations:[],mappings:[]}}),{status:200,headers:{'Content-Type':'application/json'}});};
 assert.equal((await defaultWorkspace(registry,context,'forward',local,{localForward:true})).id,'engineering');
 assert.deepEqual(calls.map(x=>x.path),['/api/forward-local/v1/configuration']);
 assert.equal(calls[0].options.credentials,'same-origin');
 await assert.rejects(defaultWorkspace(registry,context,'central',local,{localForward:true}),/业务配置无效/);
});
test('local forward enters realtime for configured channels or destinations, and keeps blank or unauthorized setup',async()=>{
 const response=(configuration,generation='1')=>async()=>new Response(JSON.stringify({schemaVersion:1,ok:true,generation,sha256:'a'.repeat(64),configuration:{schemaVersion:1,channels:[],points:[],destinations:[],mappings:[],...configuration}}),{status:200,headers:{'Content-Type':'application/json'}});
 assert.equal((await defaultWorkspace(registry,context,'forward',response({channels:[{id:'c',enabled:false}]}),{localForward:true})).id,'ops');
 assert.equal((await defaultWorkspace(registry,context,'forward',response({destinations:[{id:'d'}]}),{localForward:true})).id,'ops');
 assert.equal((await defaultWorkspace(registry,context,'forward',response({}),{localForward:true})).id,'engineering');
 const restricted={...context,workspaces:context.workspaces.filter(w=>w.id!=='ops')};
 assert.equal((await defaultWorkspace(registry,restricted,'forward',response({channels:[{id:'c'}]}),{localForward:true})).id,'engineering');
 await assert.rejects(defaultWorkspace(registry,context,'forward',async()=>new Response('{}',{status:503,headers:{'Content-Type':'application/json'}}),{localForward:true}));
});
