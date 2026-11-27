import test from 'node:test';
import assert from 'node:assert/strict';
import {acquisitionPointLabel,readEquipmentPointSources} from '../workspaces/engineering/auxiliary-equipment-sources.mjs';
import {publishedFixture} from './fixtures/published-configuration.mjs';
const response=(body,status=200)=>new Response(JSON.stringify(body),{status});
function fixture(readOnly=false){
 const body=publishedFixture(),device=body.directory.equipment[0],context={projectId:body.projectId,revisionId:body.revisionId,readOnly};
 const setup={schemaVersion:'1',projectId:body.projectId,revisionId:body.revisionId,revisionRowVersion:body.revisionRowVersion,setup:{scheme:'auxiliary',sources:[{channelId:'channel-1',name:'公共采集装置'}]}};
 const calls=[];
 const fetcher=async(url,options)=>{
  calls.push({url,options});const query=new URL(url,'http://test').searchParams;
  if(url.includes('/engineering/setup'))return response(setup);
  if(url.includes('/engineering/published/page'))return response({...body,pointCount:1,nextAfterPointId:null,filter:{channelId:'',equipmentId:device.equipmentId,text:''}});
  return response({schemaVersion:'1',projectId:body.projectId,revisionId:body.revisionId,revisionRowVersion:body.revisionRowVersion,points:body.points.filter(p=>p.pointId===query.get('text')),nextAfterPointId:null});
 };
 return {body,device,context,setup,calls,fetcher,read:()=>readEquipmentPointSources({context,device,revisionRowVersion:body.revisionRowVersion,fetcher})};
}
test('point labels identify the acquisition device and actual point number, never internal IDs',()=>{
 const point={id:'long-internal-point',inputs:[{channelId:'long-internal-channel',ioa:0,enabled:true}]};
 assert.equal(acquisitionPointLabel(point,{'long-internal-channel':'公共采集装置'}),'公共采集装置 · 0号点');
 assert.equal(acquisitionPointLabel(point),'采集设备待核验 · 0号点');
 assert.equal(acquisitionPointLabel(null),'已绑定 · 来源待核验');
 assert.equal(acquisitionPointLabel({inputs:[]}),'未配置采集来源');
});
test('multiple sources and disabled inputs are explicit instead of choosing an arbitrary source',()=>{
 const inputs=[{channelId:'c1',ioa:101,enabled:true},{channelId:'c2',ioa:7,enabled:true}];
 assert.equal(acquisitionPointLabel({inputs},{c1:'装置甲',c2:'装置乙'}),'多来源：装置甲 · 101号点；装置乙 · 7号点');
 assert.equal(acquisitionPointLabel({inputs:[{...inputs[0],enabled:false}]},{c1:'装置甲'}),'装置甲 · 101号点（停用）');
 assert.equal(acquisitionPointLabel({inputs:[{channelId:'constructor',enabled:true}]}),'采集设备待核验 · 点号待核验');
});
test('published bindings use the existing equipment-filtered snapshot, without draft reads or writes',async()=>{
 const f=fixture(true),result=await f.read();
 assert.equal(acquisitionPointLabel(result.points[0],result.channelNames),'公共采集装置 · 10号点');
 assert.equal(f.calls.length,2);assert.match(f.calls[1].url,/equipmentId=/);
 assert.match(f.calls[1].url,/expectedRevisionRowVersion=9007199254740993/);
 assert.ok(f.calls.every(c=>(c.options.method||'GET')==='GET'&&!c.url.includes('draft-points')));
 assert.equal(result.points[0].id,'point-1');
});
test('draft binding lookup keeps exact original IDs and checks the revision before showing addresses',async()=>{
 const f=fixture(),result=await f.read();
 assert.match(f.calls[1].url,/text=point-1/);assert.equal(result.points[0].inputs[0].ioa,10);
 assert.ok(f.calls.every(c=>(c.options.method||'GET')==='GET'));
});
test('a changed setup or point revision never returns mixed source labels',async()=>{
 const f=fixture();f.setup.revisionRowVersion='2';await assert.rejects(f.read(),/版本不一致/);assert.equal(f.calls.length,1);
 const g=fixture();const original=g.fetcher;
 await assert.rejects(readEquipmentPointSources({context:g.context,device:g.device,revisionRowVersion:g.body.revisionRowVersion,fetcher:async(url,options)=>{
  const reply=await original(url,options);if(url.includes('draft-points')){const body=await reply.json();return response({...body,revisionRowVersion:'2'});}return reply;
 }}),/版本已变化/);
});
test('source access denial does not fall back to another revision or a write',async()=>{
 const f=fixture(true);let calls=0;
 await assert.rejects(readEquipmentPointSources({context:f.context,device:f.device,revisionRowVersion:f.body.revisionRowVersion,fetcher:async()=>{calls++;return response({message:'无权读取'},403);}}),e=>e.status===403);
 assert.equal(calls,1);
});
