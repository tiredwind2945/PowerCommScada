import test from 'node:test';
import assert from 'node:assert/strict';
import {readInstanceState} from '../app/instance-entry.mjs';

test('startup status only reads the business installed on this instance', async () => {
  for (const business of ['forward','auxiliary','central']) {
    const calls=[];
    const state=await readInstanceState(async (path, options) => {
      calls.push({path,options});
      return {ok:true,json:async()=>({schemaVersion:'1',version:'1',business,phase:'starting'})};
    });
    assert.equal(state.business,business);
    assert.equal(calls.length,1);
    assert.equal(calls[0].path,'/api/v1/instance');
    assert.equal(calls[0].options.method,undefined);
  }
});
test('unset business and previous selection generations require a new installation', async () => {
  for (const state of [{version:'0',business:null,phase:'unconfigured'}, {version:'2',business:'central',phase:'running'}, {version:'1',business:'other',phase:'running'}]) {
    await assert.rejects(readInstanceState(async()=>({ok:true,json:async()=>({schemaVersion:'1',...state})})),/安装/);
  }
});
