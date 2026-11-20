import test from 'node:test';
import assert from 'node:assert/strict';
import {summaryBatches,readAuxiliarySummary} from '../features/auxiliary/summary-client.mjs';
import {overviewInventory} from '../features/auxiliary/overview-v2.mjs';
import {runtimeCsv,importRuntimeCsv} from '../features/auxiliary/engineering/auxiliary-runtime.mjs';
const make=(count)=>{const ids=Array.from({length:count},(_,i)=>`p-${i}`);return {ids,points:ids.map(pointId=>({pointId,canReadRealtime:true,sourceStatus:'active',sources:[{nodeId:'node-1',channelId:'c',bindingId:`b-${pointId}`,enabled:true}]})),directory:{equipment:ids.map((pointId,i)=>({equipmentId:`e-${i}`,slots:[{slotId:`s-${i}`}],pointBindings:[{slotId:`s-${i}`,pointId}]}))}};};
test('large directory uses bounded summary batches, preserves unknown slots and no fabricated device state',async()=>{
 const {ids,points,directory}=make(1100);directory.equipment[0].slots.push({slotId:'unbound'});
 const planned=summaryBatches(directory,points,ids);assert.ok(planned.batches.every(batch=>batch.length<=64&&batch.flatMap(g=>g.points).length<=128));
 let inFlight=0,maximum=0;
 const summaries=await readAuxiliarySummary({projectId:'project',revisionId:'rev',directory,points,pointIds:ids},async url=>{inFlight++;maximum=Math.max(maximum,inFlight);const groups=JSON.parse(new URL(url,'https://localhost').searchParams.get('groups'));await Promise.resolve();inFlight--;return new Response(JSON.stringify({schemaVersion:1,projectId:'project',configRevision:'rev',groups:groups.map(g=>({key:g.key,total:g.points.length,current:g.points.length,unknown:0}))}),{headers:{'content-type':'application/json'}});});
 assert.equal(maximum,1);assert.equal(Object.keys(summaries).length,1100);assert.equal(summaries['e-0'].unknown,1);assert.equal(summaries['e-0'].total,2);
 const inventory=overviewInventory([{status:'offline',dataSummary:summaries['e-0']},{status:'offline',dataSummary:summaries['e-1']}]);assert.equal(inventory.current,1);assert.equal(inventory.unknown,1);
});
test('summary refuses mismatched responses, aborts and revoked points rather than publishing partial aggregates',async()=>{
 const {ids,points,directory}=make(130);let calls=0;
 await assert.rejects(readAuxiliarySummary({projectId:'project',revisionId:'rev',directory,points,pointIds:ids},async url=>{calls++;if(calls===2)return new Response(JSON.stringify({error:{code:'POINT_ACCESS_DENIED',message:'denied'}}),{status:403,headers:{'content-type':'application/json'}});const groups=JSON.parse(new URL(url,'https://localhost').searchParams.get('groups'));return new Response(JSON.stringify({schemaVersion:1,projectId:'project',configRevision:'rev',groups:groups.map(g=>({key:g.key,total:g.points.length,current:0,unknown:g.points.length}))}),{headers:{'content-type':'application/json'}});}));assert.equal(calls,2);
 const controller=new AbortController();controller.abort();await assert.rejects(readAuxiliarySummary({projectId:'project',revisionId:'rev',directory,points,pointIds:ids,signal:controller.signal},()=>{throw Error('must not fetch');}));
});
test('mapping round trip exceeds old 2000 row cap while preserving identities and rejecting duplicate addresses',()=>{
 const rows=Array.from({length:2500},(_,i)=>({name:`点${i}`,mapping:{slotId:`s-${i}`,channelId:'c',pointId:`p-${i}`,ioa:i,typeId:30,unit:''}}));
 assert.deepEqual(importRuntimeCsv(runtimeCsv(rows),rows),rows);
 const conflict=structuredClone(rows);conflict[2499].mapping.ioa=0;assert.throws(()=>importRuntimeCsv(runtimeCsv(conflict),rows),/重复/);
});

test('mapping accepts the shared 40000 row boundary and rejects oversize input',()=>{
 const rows=Array.from({length:40000},(_,i)=>({name:`点${i}`,mapping:{slotId:`s-${i}`,channelId:'c',pointId:`p-${i}`,ioa:i,typeId:30,unit:''}}));
 const result=importRuntimeCsv(runtimeCsv(rows),rows);assert.equal(result.length,40000);assert.deepEqual(result.at(-1),rows.at(-1));
 const extra=[...rows,{name:'超限',mapping:{slotId:'s-extra',channelId:'c',pointId:'p-extra',ioa:40000,typeId:30,unit:''}}];
 assert.throws(()=>importRuntimeCsv(runtimeCsv(extra),extra),/40000/);
 assert.throws(()=>importRuntimeCsv('x'.repeat(8*1024*1024+1),rows),/8 MiB/);
});
