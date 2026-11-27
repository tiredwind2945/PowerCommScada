import test from 'node:test';
import assert from 'node:assert/strict';
import {createStationInitialization,validStationInfo,stationInfoErrors,withStationInfo} from '../features/project/station-info.mjs';

const station={name:'育仁变电站',voltageLevel:'110',city:'杭州市'};
const json=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}});
function fixture(options={}) {
  const state={project:{projectId:'p',name:'默认工程',rowVersion:'1',status:'pending_activation',activeRevisionId:null},info:null,writes:[],...options};
  const fetchImpl=async(url,request={})=>{
    const path=new URL(url,'http://test').pathname;
    if(path==='/api/v1/projects')return json({schemaVersion:'1',projects:[state.project],nextAfterProjectId:null},state.directoryFailure?503:200);
    if(path==='/api/v1/draft-revisions/list')return json({schemaVersion:'1',projectId:'p',projectRowVersion:state.project.rowVersion,activeRevisionId:null,drafts:state.info?[{revisionId:state.info.revisionId,status:'draft',basedOnRevisionId:null}]:[],nextBeforeRevisionNumber:null});
    if(path==='/api/v1/engineering/operation')return state.receipt?json(state.receipt):json({},404);
    if(request.method==='POST') {
      const body=JSON.parse(request.body);state.writes.push({path,body});
      if(state.reject)return json({message:'写入被拒绝'},422);
      state.project={...state.project,name:body.name||state.project.name,rowVersion:'2'};
      const setup=body.setup||{schemaVersion:1,projectId:'p',scheme:'auxiliary',sources:[],drawings:[],resolutions:{},stationInfo:body.stationInfo};
      state.info={schemaVersion:'1',projectId:'p',projectName:state.project.name,projectRowVersion:'2',revisionId:body.revisionId,revisionRowVersion:'1',setupRowVersion:'1',nodeIds:['node-1'],setup};
      state.receipt={schemaVersion:'1',projectId:'p',revisionId:body.revisionId,operationId:body.operationId,action:path.endsWith('initialize')?'initialize':'save',setupRowVersion:'1',revisionRowVersion:'1'};
      if(state.lostResponse)throw Error('response lost');
      return json(state.receipt);
    }
    if(path==='/api/v1/engineering/setup')return state.readbackFailure?json({message:'读回失败'},422):json(state.info);
    throw Error(`Unexpected ${path}`);
  };
  const storageData=new Map(),storage={getItem:k=>storageData.get(k)||null,setItem:(k,v)=>storageData.set(k,v),removeItem:k=>storageData.delete(k)};
  const create=()=>createStationInitialization({business:'auxiliary',csrfToken:'csrf',actorUserId:'admin',fetchImpl,journalOptions:{storage,legacy:storage,locks:{request:async(_key,_options,fn)=>fn({})}}});
  return {state,create};
}
test('station info accepts exactly the three required fields',()=>{
  assert.equal(validStationInfo(station),true);
  for(const value of [{...station,name:''},{...station,city:' '},{...station,voltageLevel:'999'},{...station,name:' x'},{...station,city:'x\ny'},{...station,address:'x'}])assert.equal(validStationInfo(value),false);
  assert.equal(Object.keys(stationInfoErrors({})).length,3);
});
test('first login creates one empty engineering revision with station info, without publish',async()=>{
  const {state,create}=fixture(),service=create();assert.equal((await service.load()).initialized,false);
  const result=await service.save(station);assert.deepEqual(result.setup.stationInfo,station);
  assert.equal(state.writes.length,1);assert.equal(state.writes[0].path,'/api/v1/engineering/initialize');
  assert.equal(state.writes[0].body.name,station.name);assert.deepEqual(result.setup.sources,[]);
  assert.equal((await create().load()).initialized,true);assert.equal(state.writes.length,1);
});
test('lost initialization response recovers original receipt without duplicate write',async()=>{
  const {state,create}=fixture({lostResponse:true}),service=create();await service.load();await service.save(station);
  assert.equal(state.writes.length,1);assert.equal((await create().load()).initialized,true);
});
test('failed readback blocks repeating initialization and reload proves completion',async()=>{
  const {state,create}=fixture({readbackFailure:true}),service=create();await service.load();await assert.rejects(service.save(station),/读回失败/);
  await assert.rejects(service.save(station),/先重新读取/);assert.equal(state.writes.length,1);
  state.readbackFailure=false;assert.equal((await service.load()).initialized,true);
});
test('rejected initialization remains incomplete and requires reread before retry',async()=>{
  const {state,create}=fixture({reject:true}),service=create();await service.load();await assert.rejects(service.save(station),/写入被拒绝/);
  assert.equal(state.info,null);state.reject=false;await service.load();await service.save(station);assert.equal(state.writes.length,2);
});
test('directory failure never becomes an empty initializable project',async()=>{
  const {state,create}=fixture({directoryFailure:true}),service=create();await assert.rejects(service.load());assert.equal(state.writes.length,0);
});
test('station edit preserves identifiers and files and changes only matching station labels',()=>{
  const original={stationInfo:station,sources:[{channelId:'c1',stationCode:'site',stationName:station.name,files:[{fileId:'f'}]},{channelId:'c2',stationName:'别站'}],auxiliaryDraft:{stationName:station.name,identitySeed:'stable'},generatedTemplateVersion:'v1'};
  const changed=withStationInfo(original,{...station,name:'新站名'});
  assert.equal(changed.sources[0].stationCode,'site');assert.equal(changed.sources[0].channelId,'c1');assert.deepEqual(changed.sources[0].files,[{fileId:'f'}]);
  assert.equal(changed.sources[0].stationName,'新站名');assert.equal(changed.sources[1].stationName,'别站');assert.equal(changed.auxiliaryDraft.identitySeed,'stable');assert.equal(original.stationInfo.name,station.name);
});

test('published station skips initialization even when an editing directory is unavailable',async()=>{
  const {state,create}=fixture();const service=create();await service.load();await service.save(station);
  state.project={...state.project,status:'active',activeRevisionId:state.info.revisionId};
  assert.equal((await create().load()).initialized,true);assert.equal(state.writes.length,1);
});

test('published legacy input enters the existing project without initializing or migrating it',async()=>{
  const {state,create}=fixture();const service=create();await service.load();await service.save(station);
  state.project={...state.project,status:'active',activeRevisionId:state.info.revisionId};
  delete state.info.setup.stationInfo;
  const before=structuredClone(state.info),writes=state.writes.length;
  assert.deepEqual(await create().load(),{stationInfo:null,initialized:true});
  assert.deepEqual(state.info,before);assert.equal(state.writes.length,writes);
});

test('published input with invalid station information or a different business remains blocked',async()=>{
  const {state,create}=fixture();const service=create();await service.load();await service.save(station);
  state.project={...state.project,status:'active',activeRevisionId:state.info.revisionId};
  const writes=state.writes.length;
  state.info.setup.stationInfo=null;
  await assert.rejects(create().load(),/已发布工程站点信息无法核验/);
  delete state.info.setup.stationInfo;state.info.setup.scheme='central';
  await assert.rejects(create().load(),/已发布工程站点信息无法核验/);
  assert.equal(state.writes.length,writes);
});
