// Isolated UI fixture. Any request outside the engineering configuration APIs fails.
import React from 'react';
import {createRoot} from 'react-dom/client';
import {ScadaPoints} from '../features/points/ScadaPoints.jsx';
import {ForwardingEditor} from '../features/forwarding/ForwardingEditor.jsx';
import {createDestination} from '../features/forwarding/model.mjs';
import '../workspaces/engineering/engineering.css';

const writes=[];
let configuration,version=1;
const sha='d'.repeat(64),projectId='project-fixture',revisionId='draft-fixture';
globalThis.fetch=async(input,options={})=>{
  const url=new URL(input,'https://fixture.invalid');
  const base={projectId,revisionId,revisionRowVersion:String(version)};
  const envelope={schemaVersion:1,...base,configurationRowVersion:String(version-1),contentSha256:sha};
  if(url.pathname==='/api/v1/draft-points/list'){
    return Response.json({...base,schemaVersion:'1',points:[],nextAfterPointId:null,pageNumber:1,totalCount:0,totalPages:1,
      pageSize:Number(url.searchParams.get('limit')),afterPointId:null});
  }
  if(url.pathname==='/api/v1/forwarding/draft'&&options.method==='PUT'){
    const body=JSON.parse(options.body);
    if(body.expectedRevisionRowVersion!==String(version)||options.headers['X-CSRF-Token']!=='fixture')return Response.json({code:'CAS'},{status:409});
    writes.push(body.configuration);configuration=body.configuration;version++;
    return Response.json({...envelope,operationId:body.operationId,replayed:false,configurationRowVersion:String(version-1),revisionRowVersion:String(version)});
  }
  if(url.pathname==='/api/v1/forwarding/draft')return Response.json({...envelope,configuration});
  const definitions=[['analog','analog','设定关联遥测','kV'],['feedback','analog','设定反馈遥测','kV'],['status','single_point','断路器位置','']];
  if(url.pathname==='/api/v1/equipment/draft')return Response.json({schemaVersion:1,...base,rowVersion:'1',directory:{
    schemaVersion:1,projectId,stations:[{stationId:'station',name:'模拟站',code:'',description:''}],areas:[],
    equipment:[{equipmentId:'device',stationId:'station',areaId:'',name:'模拟设备',category:'general',code:'',description:'',
      configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],
      slots:definitions.map(([pointId,type,name,unit])=>({slotId:pointId,name,allowedPointTypes:[type],unit,required:true})),
      pointBindings:definitions.map(([pointId])=>({pointId,slotId:pointId,bindingId:pointId+'-slot'}))}]}});
  if(url.pathname==='/api/v1/draft-channels/list')return Response.json({schemaVersion:'1',...base,nextAfterChannelId:null,
    channels:[{channelId:'c1',nodeId:'node',rowVersion:'1',enabled:true,role:'acquisition',protocolId:'iec104',iec104Client:{commonAddress:7}}]});
  if(url.pathname==='/api/v1/forwarding/sources/page'){
    const request=JSON.parse(options.body);
    const ids=request.selectedPointIds;
    const points=ids?definitions.filter(([id,type])=>ids.includes(id)&&type===request.pointType).map(([pointId,type,name,unit],i)=>({
      pointId,type,name,unit,sourceStatus:'active',selectionIndex:ids.indexOf(pointId),
      sources:[{bindingId:pointId+'-bind',channelId:'c1',nodeId:'node',ioa:i+1,typeId:type==='analog'?13:1,enabled:true}]
    })):[];
    return Response.json({schemaVersion:1,...base,nodes:[{nodeId:'node'}],points,
      channels:[],nextAfterPointId:'',totalCount:points.length,totalPages:1,pageSize:request.pageSize,pageNumber:1});
  }
  if(url.pathname==='/api/v1/forwarding/sources')return Response.json({schemaVersion:1,...base,nodes:[{nodeId:'node'}],points:[],nextAfterPointId:''});
  throw Error('Unexpected URL: '+url.pathname);
};
const root=createRoot(document.querySelector('#app'));
const ctx={projectId,revisionId,actorUserId:'tester',csrfToken:'fixture',epoch:1,editable:true,visible:true,
  onChanged:()=>{},onSessionExpired:()=>{},onPublish:()=>{},onError:message=>{document.body.dataset.fixtureError=message;}};
const pause=()=>new Promise(r=>setTimeout(r,24));
async function until(fn,message){for(let i=0;i<110;i++){const v=fn();if(v)return v;await pause();}throw Error(message);}
function check(ok,error){if(!ok)throw Error(error);}
const visible=el=>el.getClientRects().length>0;
function find(label){return [...document.querySelectorAll('button')].find(b=>b.textContent.trim()===label&&visible(b));}
async function click(label){const b=await until(()=>{const b=find(label);return b&&!b.disabled&&b.getAttribute('aria-disabled')!=='true'&&b;},'Unavailable: '+label);b.click();await pause();}
function change(control,value){
  if(!control)throw Error('missing form control: '+value);
  const source=control instanceof HTMLSelectElement?HTMLSelectElement.prototype:HTMLInputElement.prototype;
  Object.getOwnPropertyDescriptor(source,'value').set.call(control,value);
  control.dispatchEvent(new Event(control instanceof HTMLSelectElement?'change':'input',{bubbles:true}));
}
function field(label){const el=[...document.querySelectorAll('label')].find(l=>l.textContent.startsWith(label)&&visible(l));return el?.querySelector('input,select');}
const result=document.querySelector('#result');
try{
  for(const business of ['auxiliary','central']){
    configuration={schemaVersion:2,projectId,destinations:[{...createDestination('iec104Server','node'),destinationId:'dst',name:'模拟主站',enabled:true}],mappings:[],iec104Ranges:[]};
    version=1;
    root.render(<ScadaPoints key={business} context={{...ctx,business}} embedded drawer fixedChannelId="c1"/>);
    await click('遥控');await click('添加遥控点');
    for(const label of ['设备 ID','负责节点 ID','关联点 ID','点位绑定 ID','公共地址','来源代次'])check(!field(label),'unexpected technical field: '+label);
    change(await until(()=>{const control=field('设备');return control&&!control.disabled&&control;},'device not loaded'),'device');
    change(await until(()=>{const control=field('关联遥信');return control&&!control.disabled&&control;},'status options not loaded'),'status');
    change(field('命令地址'),'741');
    await click('保存');
    await until(()=>configuration.controlPoints?.length===1,'control draft not saved');
    await click('遥调');await click('添加遥调点');
    change(await until(()=>{const control=field('设备');return control&&!control.disabled&&control;},'device not loaded'),'device');
    change(await until(()=>{const control=field('关联遥测');return control&&!control.disabled&&control;},'analog options not loaded'),'analog');
    change(await until(()=>{const control=field('反馈遥测');return control&&!control.disabled&&control;},'feedback options not loaded'),'feedback');
    for(const [label,value] of [['命令地址','742'],['下限','16'],['上限','30'],['最小调节步长','0.5']])change(field(label),value);
    await click('保存');
    await until(()=>configuration.controlPoints?.length===2,'setpoint draft not saved');
    check(configuration.controlPoints.every(p=>p.enabled===false&&p.protocolControl.commonAddress===7&&p.nodeId==='node'),
      'configuration-only guard or derived metadata did not persist');
    check(configuration.controlPoints[1].operation.unit==='kV'&&configuration.controlPoints[1].feedback.bindingId==='feedback-bind',
      'setpoint unit or feedback cannot be derived');
    root.render(<ForwardingEditor key={business} context={{...ctx,business}}/>);
    await click('转发点维护');
    await click('遥控');
    change(field('下游控制点'),configuration.controlPoints[0].targetId);change(field('上级命令 IOA'),'951');
    await click('添加映射到草稿');
    await click('遥调');
    change(field('下游控制点'),configuration.controlPoints[1].targetId);change(field('上级命令 IOA'),'952');
    await click('添加映射到草稿');
    const save=[...document.querySelectorAll('button')].find(b=>visible(b)&&/保存并生效|保存转发草稿|保存转发配置|保存配置/.test(b.textContent)&&!b.disabled);
    if(!save)throw Error('forward save missing: '+[...document.querySelectorAll('button')].filter(visible).map(b=>b.textContent.trim()).join(','));
    save.click();
    await until(()=>configuration.controlMappings?.length===2,'mapping draft did not save: '+document.body.dataset.fixtureError);
    check(configuration.controlMappings.map(r=>r.ioa).join()==='951,952','incorrect mapping scope');
  }
  check(writes.length===6,'unexpected configuration writes');
  result.dataset.status='passed';result.textContent='PASS: auxiliary and central acquisition and forwarding use the same four-remote configuration path';
}catch(error){result.dataset.status='failed';result.textContent='FAIL: '+error.message;}
