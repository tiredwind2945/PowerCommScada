import test from 'node:test';
import assert from 'node:assert/strict';
import {readCurrentProject} from '../features/project/current-project.mjs';
const project = {projectId:'project-1', name:'当前工程', status:'pending_activation', activeRevisionId:null};
const directory = projects => ({schemaVersion:'1', projects, nextAfterProjectId:null});
test('unpublished project resolves without reading runtime point scopes', async () => {
  const calls=[];
  const result=await readCurrentProject({request:async path=>{calls.push(path);return directory([project]);}});
  assert.equal(result.activeRevisionId,null);assert.deepEqual(calls,['/api/v1/projects?limit=2']);
});
test('missing, ambiguous, stale context and malformed status are distinct', async () => {
  assert.equal(await readCurrentProject({request:async()=>directory([])}),null);
  for(const body of [directory([project, {...project,projectId:'other'}]),{...directory([project]),nextAfterProjectId:'next'},directory([{...project,activeRevisionId:undefined}]),directory([{...project,status:'disabled'}])])
    await assert.rejects(readCurrentProject({request:async()=>body}));
  await assert.rejects(readCurrentProject({projectId:'old-project',request:async()=>directory([project])}),/上下文异常/);
});
test('runtime-only role uses its authorized catalog; an empty catalog is not proof of an unpublished project', async () => {
  const calls=[];
  const request=async path=>{calls.push(path);if(path.startsWith('/api/v1/projects'))throw Object.assign(Error('denied'),{status:403});return {schemaVersion:1,projects:[{...project,status:'active',activeRevisionId:'published'}],nextAfterProjectId:null};};
  assert.equal((await readCurrentProject({request})).activeRevisionId,'published');assert.equal(calls.length,2);
  await assert.rejects(readCurrentProject({request:async path=>{if(path.startsWith('/api/v1/projects'))throw Object.assign(Error('denied'),{status:403});return {schemaVersion:1,projects:[]};}}),/发布状态与访问权限/);
});
test('network, unauthorized and scope failures propagate without turning into empty state', async () => {
  for(const status of [0,401,409,503]) {let calls=0;const error=Object.assign(Error('unavailable'),{status});await assert.rejects(readCurrentProject({request:async()=>{calls++;throw error;}}),value=>value===error);assert.equal(calls,1);}
});
