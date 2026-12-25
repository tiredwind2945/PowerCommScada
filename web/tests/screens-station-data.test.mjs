import test from 'node:test';
import assert from 'node:assert/strict';
import catalog from '../../contracts/equipment/v1/primary-wiring.example.json' with {type:'json'};
import original from '../../contracts/screens/v1/examples/primary-wiring.scene.json' with {type:'json'};
import {prepareStation,selectStation} from '../features/screens/station-plan.mjs';
import {loadStationSnapshot,commitStation,readRollback} from '../features/screens/station-data.mjs';
import {readScreenBatch,reconcileScreenBatch,lastWiringBatch} from '../features/screens/batch-save.mjs';

const station='station-1';
function changeDirectory() {
  const d=structuredClone(catalog);
  d.primaryWiring.devices[2].terminals[0].nodeId='bus-10';
  return d;
}
const context={actorUserId:'engineer',projectId:catalog.projectId,revisionId:'draft'};
const signal=new AbortController().signal;

function fixture(count=1) {
  const local=new Map();
  const storage={getItem:key=>local.get(key),setItem:(k,v)=>local.set(k,v),removeItem:key=>local.delete(key)};
  const latest=new Map(Array.from({length:count},(_,i)=>['doc'+i,{...original,screenId:'doc'+i}]));
  const initial=new Map(latest);
  let directory=catalog, revision=5,row=2,version=3;
  const receipts=new Map(),written=[];
  const header=()=>({projectId:context.projectId,revisionId:'draft',revisionRowVersion:String(revision)});
  const entries=()=>[...latest.keys()].map(screenId=>({screenId,rowVersion:String(row)}));
  const client={draft:async()=>({...header(),directory,rowVersion:String(version)})};
  const screens={
    completeList:async()=>({...header(),complete:true,screens:entries()}),
    get:async id=>({...header(),scene:latest.get(id),rowVersion:String(row)}),
    saveBatch:async(operationId,items,expected,abort,wiring)=>{
      written.push(operationId);
      assert.equal(expected,String(revision));
      assert.equal(abort,signal);
      assert.equal(wiring.expectedDirectoryRowVersion,String(version));
      if (wiring.rollbackOf) {
        assert(receipts.has(wiring.rollbackOf));
        assert.deepEqual(items,[]);
        for (const [id,scene] of initial) latest.set(id,scene);
        directory=catalog;
      } else {
        assert.deepEqual(wiring.directory,changeDirectory());
        assert.equal(items.length,count);
        for (const item of items) {
          assert.equal(item.expectedScreenRowVersion,String(row));
          latest.set(item.scene.screenId,item.scene);
        }
        directory=wiring.directory;
      }
      revision+=count+1;
      row++;
      const result={...header(),schemaVersion:1,operationId,directoryRowVersion:String(++version),screens:entries()};
      if (wiring.rollbackOf) result.rollbackOf=wiring.rollbackOf;
      receipts.set(operationId,result);
      return result;
    },
    batchOperation:async id=>receipts.get(id)
  };
  return {context,storage,client,screens,written,signal,mutate:()=>revision++};
}
async function ready(args) {
  const source=await loadStationSnapshot(args);
  const plan=selectStation(prepareStation(source,station,
    {candidate:changeDirectory(),kind:'model',local:source.records[0].scene}));
  assert.equal(plan.ready,true);
  return {...args,source,plan};
}

test('bounded consistent snapshot rejects partial reads, stale base, stale screen, and cancellation',async()=>{
  const args=fixture(7),{screens}=args;
  const {get,completeList}=screens;
  let active=0,maxActive=0;
  screens.get=async(...values)=>{
    active++;
    maxActive=Math.max(maxActive,active);
    await new Promise(resolve=>setImmediate(resolve));
    active--;
    return get(...values);
  };
  const good=await loadStationSnapshot(args);
  assert.equal(good.records.length,7);
  assert.equal(maxActive,4);
  await assert.rejects(loadStationSnapshot({...args,base:{...good.base,rowVersion:'2'}}),/失效/);
  await assert.rejects(loadStationSnapshot({...args,screenId:'doc1',rowVersion:'1'}),/保存新画面/);
  await assert.rejects(loadStationSnapshot({...args,signal:AbortSignal.abort()}),{name:'AbortError'});
  screens.completeList=async()=>({...await completeList(),complete:false});
  await assert.rejects(loadStationSnapshot(args),/完整/);
  screens.completeList=completeList;
  screens.get=async id=>({...await get(id),rowVersion:'8'});
  await assert.rejects(loadStationSnapshot(args),/已变化/);
  screens.get=async id=>{const result=await get(id);if(id==='doc6') args.mutate();return result;};
  await assert.rejects(loadStationSnapshot(args),/已变化/);
  assert.equal(args.written.length,0);
});

test('one joint write, receipt check after reload and rollback with monotonically increasing versions',async()=>{
  const args=fixture(2);
  const saved=await commitStation(await ready(args));
  const op=saved.receipt.operationId;
  assert.deepEqual(saved.base.directory,changeDirectory());
  assert.equal(saved.page.revisionRowVersion,'8');
  assert.deepEqual(saved.records.map(r=>r.rowVersion),['3','3']);
  assert.equal(readScreenBatch(context,args.storage),null);
  assert.equal(lastWiringBatch(context,args.storage),op);
  assert.equal(lastWiringBatch({...context,actorUserId:'other'},args.storage),'');
  const source=await loadStationSnapshot(args);
  assert.deepEqual(await readRollback(args.screens,source,op,signal),saved.receipt);
  const restored=await commitStation({...args,source,rollbackId:op});
  assert.equal(restored.page.revisionRowVersion,'11');
  assert.equal(restored.base.rowVersion,'5');
  assert.deepEqual(restored.base.directory,catalog);
  assert.deepEqual(restored.records.map(r=>r.rowVersion),['4','4']);
  assert.deepEqual(restored.records[0].scene.elements,original.elements);
  assert.equal(lastWiringBatch(context,args.storage),'');
  await assert.rejects(readRollback(args.screens,restored,op,signal),/后续修改/);
  await assert.rejects(readRollback(args.screens,restored,restored.receipt.operationId,signal),/不是/);
  assert.equal(args.written.length,2);
});

test('changed revision before submission prevents the write and stale receipt cannot roll back later changes',async()=>{
  const args=await ready(fixture());
  args.mutate();
  await assert.rejects(commitStation(args),/已变化/);
  assert.equal(args.written.length,0);
  const saved=await commitStation(await ready(args));
  const id=saved.receipt.operationId;
  const source=await loadStationSnapshot(args);
  for (const patch of [{revisionId:'other'},{wiringBefore:{}},{directoryRowVersion:'9'},
    {screens:[{screenId:'doc0',rowVersion:'5'}]}]) {
    await assert.rejects(readRollback({batchOperation:async()=>({...saved.receipt,...patch})},source,id,signal));
  }
  args.mutate();
  await assert.rejects(commitStation({...args,source:await loadStationSnapshot(args),rollbackId:id}),/后续修改/);
  assert.equal(args.written.length,1);
});

test('connection loss retains only a scoped lookup intent and reconciliation never resubmits',async()=>{
  const args=await ready(fixture());
  const {screens,storage}=args;
  const save=screens.saveBatch;
  screens.saveBatch=async(...values)=>{await save(...values);throw new Error('offline');};
  await assert.rejects(commitStation(args),/offline/);
  const intent=readScreenBatch(context,storage);
  assert.equal(intent.operationId,args.written[0]);
  assert(!/primaryWiring|elements/.test(JSON.stringify(intent)));
  assert.equal(lastWiringBatch(context,storage),'');
  const result=await reconcileScreenBatch(screens,context,intent,{storage,signal});
  assert.equal(lastWiringBatch(context,storage),result.operationId);
  assert.equal(args.written.length,1);
  const source=await loadStationSnapshot(args);
  await assert.rejects(commitStation({...args,source,rollbackId:result.operationId}),/offline/);
  const reverse=readScreenBatch(context,storage);
  assert.equal(reverse.rollbackOf,result.operationId);
  await reconcileScreenBatch(screens,context,reverse,{storage,signal});
  assert.equal(lastWiringBatch(context,storage),'');
  assert.equal(args.written.length,2);
});

test('definite rejection, malformed acknowledgement and committed readback failure are distinct',async()=>{
  for (const kind of ['denied','malformed','read']) {
    const args=await ready(fixture());
    const {screens,storage}=args, save=screens.saveBatch;
    screens.saveBatch=async(...values)=>{
      if (kind==='denied') throw Object.assign(new Error('denied'),{status:403});
      const result=await save(...values);
      if (kind==='malformed') return {...result,directoryRowVersion:'8'};
      screens.get=async id=>({...(await args.client.draft()),rowVersion:'3',scene:{...original,screenId:id}});
      return result;
    };
    await assert.rejects(commitStation(args),e=>!!e.committed===(kind==='read'));
    assert.equal(!!readScreenBatch(context,storage),kind==='malformed');
    assert.equal(!!lastWiringBatch(context,storage),kind==='read');
  }
});
