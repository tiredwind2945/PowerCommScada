import test from 'node:test';
import assert from 'node:assert/strict';
import {publishFromExplicitClick} from '../features/project/publish-from-click.mjs';
test('one Publish click prepares then dispatches once without another confirmation', async()=>{
  const calls=[];
  assert.equal(await publishFromExplicitClick({current:()=>true,prepare:async()=>calls.push('prepare'),ready:()=>true,dispatch:async()=>calls.push('dispatch')}),true);
  assert.deepEqual(calls,['prepare','dispatch']);
});
test('errors, unknown tasks, edits and context changes never dispatch',async()=>{
  for(const stopped of ['unknown','edited','revoked','failed']) {
    let current=true;
    const run=publishFromExplicitClick({current:()=>current,prepare:async()=>{if(stopped==='failed')throw Error('invalid');if(['edited','revoked'].includes(stopped))current=false;},ready:()=>stopped!=='unknown',dispatch:()=>assert.fail('must not dispatch')});
    if(stopped==='failed')await assert.rejects(run,/invalid/);else assert.equal(await run,false);
  }
});
