import test from 'node:test';
import assert from 'node:assert/strict';
import {suggestPointUnits} from '../shared/point-ui/model.mjs';
import {savePointUnits} from '../features/points/bulk-units.mjs';
test('unit suggestions distinguish explicit notation, ambiguous scale and status',()=>{
 for(const [name,type,explicit,candidates] of [['电压(kV)','analog','kV',[]],['电流（A）','analog','A',[]],['温度[℃]','analog','℃',[]],['母线电压','analog','',['V','kV']],['电流越限(A)','single_point','',[]],['电流告警(A)','analog','',[]],['功率因数','analog','',[]],['功率(mw)','analog','',['W','kW','MW']]])assert.deepEqual(suggestPointUnits({name,type}),{explicit,candidates});
});
test('bulk units retain bindings/history and chain revision CAS',async()=>{
 let version=4;const writes=[];const points=[{id:'p1',rowVersion:'2',inputs:[{ioa:10}],historyPolicy:{onValueChange:true}},{id:'p2',rowVersion:'8',inputs:[]}];
 const client={save:async(r,v,p,edit)=>{assert.equal(v,String(version));assert.equal(edit,true);writes.push(p);version++;},list:async()=>({revisionRowVersion:String(version)})};
 assert.equal((await savePointUnits({client,revisionId:'r',revisionRowVersion:'4',points,unit:'kV'})).saved,2);
 assert.deepEqual(writes,points.map(p=>({...p,unit:'kV'})));
});
test('bulk units stop on unknown result without retrying remaining points',async()=>{
 const calls=[];const client={save:async(r,v,p)=>{calls.push(p.id);if(p.id==='b')throw Object.assign(Error('unknown'),{status:503});},list:async()=>({revisionRowVersion:'2'})};
 await assert.rejects(savePointUnits({client,revisionId:'r',revisionRowVersion:'1',points:['a','b','c'].map(id=>({id})),unit:''}),e=>e.saved===1&&e.status===503);assert.deepEqual(calls,['a','b']);
});
test('batch stops on authorization loss and on concurrent revision change',async()=>{
 for(const status of [403,409]){
  let calls=0;const client={save:async()=>{calls++;throw Object.assign(Error('denied/conflict'),{status});}};
  await assert.rejects(savePointUnits({client,revisionId:'r',revisionRowVersion:'1',points:[{id:'a'},{id:'b'}],unit:'A'}),e=>e.status===status&&e.saved===0);assert.equal(calls,1);
 }
 let calls=0;const client={save:async()=>{calls++;},list:async()=>({revisionRowVersion:'3'})};
 await assert.rejects(savePointUnits({client,revisionId:'r',revisionRowVersion:'1',points:[{id:'a'},{id:'b'}],unit:'A'}),e=>e.saved===1);assert.equal(calls,1);
});
