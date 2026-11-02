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
