import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {generateStationSplit} from '../../tests/acceptance/generate_station_split.mjs';
import {parseStationTemplate,stationTemplate} from '../features/screens/station-template.mjs';
import {planStationBook,measureStationBook,stationBookReview} from '../features/screens/station-book.mjs';
import {pointTargets,schemeMatches,bulkPointChoices,withStandardPoints} from '../features/screens/standard-points.mjs';
import {createScene} from '../features/screens/model.mjs';
import {commitStation,readRollback} from '../features/screens/station-data.mjs';
import {saveScreenBatch,readScreenBatch,reconcileScreenBatch,lastWiringBatch} from '../features/screens/batch-save.mjs';

const projectId='book',stationId='target',revisionId='draft',context={projectId,revisionId,actorUserId:'operator'};
const sample=generateStationSplit(projectId);
const signal=new AbortController().signal;
function prepare(directory=structuredClone(sample.original)) {
  const template=stationTemplate(directory,'source');
  const points=new Map(structuredClone(sample.points).map(p=>[p.pointId,p]));
  const book=planStationBook(directory,stationId,{template,maxFeeders:2});
  const config=book.initialConfig;
  const matches=()=>schemeMatches(book,stationId,pointTargets(book),config,points);
  const source={page:{complete:true,projectId,revisionId,revisionRowVersion:'4',screens:[]},
    records:[],base:{directory,rowVersion:'2'},points};
  return {directory,points,source,book,config,matches};
}
function matched() {
  const state=prepare(),{book,config,matches,points,source}=state;
  const rows=matches(),choices=bulkPointChoices(rows,bulkPointChoices(rows,config.choices),'normal');
  const result=measureStationBook(withStandardPoints(book,stationId,{...config,choices},points));
  return {...state,result,plan:stationBookReview(source,result)};
}

test('本站多页预览和跨站配点不修改原站，源站标识不写入任何目标画面及方案',()=>{
  const {directory,source,book,plan,result}=matched();
  const file=new URL('../../contracts/screens/v1/examples/double-bus.station-template.json',import.meta.url);
  const template=parseStationTemplate(readFileSync(file,'utf8'));
  assert.deepEqual(stationTemplate(directory,'source'),template);
  assert.deepEqual(stationTemplate(plan.candidate,stationId),template);
  const same=planStationBook(directory,'source');
  assert.equal(same.sheets.length,2);
  assert.equal(stationBookReview(source,same).ready,true);
  assert.equal(same.candidate,directory);
  assert.deepEqual(directory,sample.original);
  assert.equal(book.sheets.flatMap(s=>s.scene.elements).filter(e=>e.binding).length,0);
  assert.deepEqual(result.sheets.map(s=>s.scene.elements.filter(e=>e.binding).length),[0,4,4]);
  assert.equal(result.pointReview.size,8);
  assert.deepEqual(plan.blockers,[]);
  assert.equal(plan.ready,true);
  assert.equal(plan.createScreens,true);
  assert.deepEqual(plan.updated.map(r=>r.rowVersion),['0','0','0']);
  assert.doesNotMatch(JSON.stringify([plan.updated,result.schemes]),/source-|原站双母线|青溪站/);
  assert.deepEqual(stationTemplate(plan.candidate,'target'),stationTemplate(directory,'source'));
  assert.deepEqual(plan.candidate.primaryWiring.schemes[0],directory.primaryWiring.schemes[0]);
});

test('目标槽引用源站逻辑点时，即使有读权限也不给出候选，人工选项不能绕过',()=>{
  const directory=structuredClone(sample.original);
  const device=directory.equipment.find(d=>d.equipmentId==='target-QF101');
  device.pointBindings.find(b=>b.slotId==='target-current').pointId='source-QF101-current';
  const {matches,config,points,book}=prepare(directory);
  const row=matches().find(r=>r.key==='target-QF101/current');
  assert.equal(row.status,'conflict');
  assert.equal(row.options.length,0);
  assert.match(row.reason,/其他站/);
  const choices=new Map([[row.key,{slotId:'target-current',pointId:'source-QF101-current',nodeId:'standard-node'}]]);
  assert.throws(()=>withStandardPoints(book,stationId,{...config,choices},points),/未确认/);
});

test('一项显示有多个来源或极性未选时不可批量套用，模板范围可调整',()=>{
  const {config,matches,points}=prepare();
  points.get('target-QF102-current').nodes.push('backup');
  const rows=matches();
  assert.equal(rows.length,8);
  assert.equal(bulkPointChoices(rows,config.choices).size,3);
  assert.equal(rows.filter(r=>r.autoPolarity).length,4);
  assert.equal(rows.find(r=>r.key==='target-QF102/current').status,'choose');
  config.templateOnly=false;
  config.roles.add('voltage');
  assert.equal(matches().length,12);
});

test('全站预检拒绝同名覆盖、画面标识复用、不完整列表、超限和点位来源变化',()=>{
  const {source,result,points}=matched(),scene=result.sheets[0].scene;
  const page=source.page;
  function existing(items) {
    const records=items.map(s=>({scene:s,rowVersion:'1',revisionId,revisionRowVersion:'4'}));
    return {...source,records,page:{...page,screens:records.map(({scene})=>({screenId:scene.screenId,rowVersion:'1'}))}};
  }
  assert.throws(()=>stationBookReview(existing([scene]),result),/标识/);
  assert.throws(()=>stationBookReview(existing([{...scene,screenId:'test'}]),result),/同名/);
  assert.throws(()=>stationBookReview({...source,page:{...page,complete:false}},result),/完整/);
  const many=Array.from({length:98},(_,i)=>createScene(projectId,'s'+i,'已存'+i));
  assert.throws(()=>stationBookReview(existing(many),result),/100 张/);
  points.get('target-QF101-current').nodes.push('another');
  assert.throws(()=>stationBookReview(source,result),/重新匹配/);
});

function clientFixture() {
  const {plan,source}=matched();
  const local=new Map(),storage={getItem:k=>local.get(k),setItem:(k,v)=>local.set(k,v),removeItem:k=>local.delete(k)};
  const receipts=new Map(),scenes=new Map(),writes=[];
  let directory=source.base.directory,revision=4,version=2;
  const header=()=>({projectId,revisionId,revisionRowVersion:String(revision)});
  const client={draft:async()=>({...header(),directory,rowVersion:String(version)})};
  const screens={
    completeList:async()=>({...header(),complete:true,screens:[...scenes.keys()].map(screenId=>({screenId,rowVersion:'1'}))}),
    get:async id=>({...header(),rowVersion:'1',scene:scenes.get(id)}),
    points:async()=>({...header(),points:sample.points,nextAfterPointId:null}),
    batchOperation:async id=>receipts.get(id),
    saveBatch:async(operationId,items,expected,abort,wiring)=>{
      assert.equal(abort,signal);
      assert.equal(expected,String(revision));
      assert.equal(wiring.expectedDirectoryRowVersion,String(version));
      const summary=[];
      if (wiring.rollbackOf) {
        assert.equal(items.length,0);
        assert(!Object.hasOwn(wiring,'createScreens'));
        directory=source.base.directory;
        for (const {screenId} of receipts.get(wiring.rollbackOf).screens) {
          assert(scenes.delete(screenId));
          summary.push({screenId,rowVersion:'0'});
        }
      } else {
        assert.equal(wiring.createScreens,true);
        for (const {scene,expectedScreenRowVersion} of items) {
          assert.equal(expectedScreenRowVersion,'0');
          scenes.set(scene.screenId,scene);
          summary.push({screenId:scene.screenId,rowVersion:'1'});
        }
        directory=wiring.directory;
      }
      writes.push(operationId);
      revision+=summary.length+1;
      const receipt={schemaVersion:1,...header(),operationId,directoryRowVersion:String(++version),createdScreens:true,
        screens:summary,...(wiring.rollbackOf && {rollbackOf:wiring.rollbackOf})};
      receipts.set(operationId,receipt);
      return receipt;
    }
  };
  return {screens,client,context,source,plan,signal,storage,scenes,writes};
}

test('整站联合新建只提交版本零，读回每图并按原回执回滚，确认全部移除',async()=>{
  const args=clientFixture(),saved=await commitStation(args);
  assert.equal(saved.records.length,3);
  const id=saved.receipt.operationId;
  assert.equal(lastWiringBatch(context,args.storage),id);
  assert.deepEqual(await readRollback(args.screens,saved,id,signal),saved.receipt);
  const restored=await commitStation({...args,source:saved,rollbackId:id,plan:undefined});
  assert.equal(args.scenes.size,0);
  assert.deepEqual(restored.records,[]);
  assert.equal(restored.page.revisionRowVersion,'12');
  assert.deepEqual(restored.base.directory,sample.original);
  assert.equal(lastWiringBatch(context,args.storage),'');
});

test('原批次回执缺少新建标记或返回错误的行版本时不解除保护，按原号查证',async()=>{
  const args=clientFixture(),{screens,storage,writes}=args;
  const save=screens.saveBatch;
  screens.saveBatch=async(...params)=>{
    const {createdScreens,...wrong}=await save(...params);
    return wrong;
  };
  await assert.rejects(commitStation(args),/批次返回范围/);
  const pending=readScreenBatch(context,storage);
  assert.equal(pending.createdScreens,true);
  const receipt=await reconcileScreenBatch(screens,context,pending,{storage});
  const latest={page:await screens.completeList(),base:await args.client.draft()};
  assert.equal(receipt.operationId,writes[0]);
  screens.saveBatch=async(...params)=>{
    const result=await save(...params);
    return {...result,screens:result.screens.map(r=>({...r,rowVersion:'2'}))};
  };
  await assert.rejects(commitStation({...args,source:latest,rollbackId:receipt.operationId}),/批次返回范围/);
  const retry=readScreenBatch(context,storage);
  assert.equal(retry.rollbackOf,writes[0]);
  await reconcileScreenBatch(screens,context,retry,{storage});
  assert.equal(writes.length,2);
  assert.equal(readScreenBatch(context,storage),null);
});

test('新建批次不能混入已有画面更新，也不允许普通联合更新携带零版本',async()=>{
  const {screens,plan,writes,storage}=clientFixture();
  const entries=plan.updated.map(r=>r.scene);
  for (const create of [true,false]) {
    const expectedVersions=new Map(entries.map((s,i)=>[s.screenId,create && i===0?'1':'0']));
    const wiringUpdate={schemaVersion:1,directory:plan.candidate,expectedDirectoryRowVersion:'2',...(create && {createScreens:true})};
    await assert.rejects(saveScreenBatch(screens,context,entries,'4',{expectedVersions,wiringUpdate,storage,signal}),/图模版本/);
  }
  assert.equal(writes.length,0);
  assert.equal(readScreenBatch(context,storage),null);
});

test('新建后出现未预览的额外画面或回滚后仍有残留时返回提交待核对',async()=>{
  for (const rollback of [false,true]) {
    const args=clientFixture(),{screens,scenes}=args;
    const saved=rollback && await commitStation(args);
    const save=screens.saveBatch;
    screens.saveBatch=async(...params)=>{
      const receipt=await save(...params);
      scenes.set(rollback?receipt.screens[0].screenId:'extra',createScene(projectId,'extra','意外画面'));
      return receipt;
    };
    await assert.rejects(commitStation({...args,...(saved && {source:saved,rollbackId:saved.receipt.operationId})}),
      e=>!!e.committed && /读回/.test(e.message));
  }
});
