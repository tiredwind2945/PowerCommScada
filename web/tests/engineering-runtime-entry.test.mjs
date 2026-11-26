import test from 'node:test';
import assert from 'node:assert/strict';
import {runtimeEntry, initialRealtimeOverview} from '../features/project/runtime-entry.mjs';

test('runtime destinations follow business and installed capabilities', () => {
  const full=new Set(['monitoring','screens','equipment']);
  assert.deepEqual(runtimeEntry('forward',full),{view:'realtime',label:'查看实时数据'});
  assert.deepEqual(runtimeEntry('auxiliary',full),{view:'screen',label:'进入辅控运行画面'});
  assert.deepEqual(runtimeEntry('central',full),{view:'realtime',label:'查看实时数据'});
  assert.deepEqual(runtimeEntry('central',new Set(['screens'])),{view:'screen',label:'进入运行监控'});
  assert.deepEqual(runtimeEntry('auxiliary',new Set(['monitoring'])),{view:'realtime',label:'查看实时数据'});
  assert.equal(runtimeEntry('forward',new Set(['screens'])),null);
  assert.equal(runtimeEntry('auxiliary',new Set(['screens'])),null);
  assert.deepEqual(runtimeEntry('auxiliary',new Set(['equipment'])),{view:'screen',label:'进入辅控运行画面'});
  assert.equal(runtimeEntry('central',new Set()),null);
});

test('forward and auxiliary share realtime overview defaults while exact targets keep point view',()=>{
  for(const business of ['forward','auxiliary']){
    assert.equal(initialRealtimeOverview({business,mode:'realtime'}),true);
    assert.equal(initialRealtimeOverview({business,mode:'history'}),false);
    assert.equal(initialRealtimeOverview({business,refreshVersion:2}),false);
    assert.equal(initialRealtimeOverview({business,refreshVersion:2,overviewRequest:1}),true);
    for(const target of ['openPoint','publicationTarget','runtimeReference'])assert.equal(initialRealtimeOverview({business,overviewRequest:1,[target]:{channelId:'c'}}),false);
  }
  assert.equal(initialRealtimeOverview({business:'central'}),false);
  assert.equal(initialRealtimeOverview({business:'central',overviewRequest:1}),true);
  assert.equal(initialRealtimeOverview({business:'central',mode:'history',overviewRequest:1}),true);
});
