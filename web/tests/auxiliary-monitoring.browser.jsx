import {auxiliaryAsset} from '../features/auxiliary/native-assets.mjs';
import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {EquipmentWorkspace} from '../workspaces/engineering/EquipmentWorkspace.jsx';
import {createMonitoring} from '../features/auxiliary/monitoring.mjs';
import {validateDirectory} from '../features/equipment/model.mjs';
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
import {mountAuxiliarySurface} from '../features/auxiliary/v2/runtime.mjs';

let revision=1,directoryVersion=1,deny=false,savedCount=0,value=false,current=true;
let directory={schemaVersion:1,projectId:'p',stations:[{stationId:'s',name:'隔离测试站',code:'TEST',description:''}],areas:[{areaId:'zone',stationId:'s',parentAreaId:'',type:'general',name:'防火一区 / 安防一区',code:'',description:'',sortOrder:0}],equipment:[]};
for(const [equipmentId,name,profileId,role] of [['controller','消防主机1','fireController','fire'],['detector','烟感1','fireDevice','fire'],['camera','关联摄像机1','camera','online'],['door','门禁1','access','open']]){
  const m={...createMonitoring(profileId),signals:[{role,slotId:'input',activeValue:false}]};
  if(profileId==='fireDevice')Object.assign(m,{controllerEquipmentId:'controller',circuit:'L-1',zoneAreaId:'zone',relatedEquipmentIds:['camera']});
  if(profileId==='access')m.zoneAreaId='zone';
  if(profileId==='camera')Object.assign(m,{externalSystemId:'video',externalObjectId:'camera-source-1'});
  directory.equipment.push({equipmentId,stationId:'s',areaId:'zone',name,category:'general',code:equipmentId,description:'隔离测试目录条目',configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots:[{slotId:'input',name:'现场原始单点',allowedPointTypes:['single_point'],unit:'',required:false}],pointBindings:[{bindingId:equipmentId+'-binding',slotId:'input',pointId:equipmentId+'-point'}],auxiliaryMonitoring:m});
}
let published=structuredClone(directory);
const points=directory.equipment.map(e=>({pointId:e.equipmentId+'-point',name:e.name+'信号',unit:'',metadataRevisionId:'r',sourceStatus:'active',sources:[{nodeId:'n',channelId:'c',bindingId:e.equipmentId+'-source',enabled:true}],canReadRealtime:true}));
function snapshot(){
  const readings=Object.fromEntries(points.map(p=>[JSON.stringify(['n',p.pointId]),{confirmed:current,state:{configRevision:'r',availability:current?'current':'stale',point:{value:{kind:'singlePoint',value},quality:{validity:'good',freshness:current?'fresh':'stale',test:false,substituted:false},sourceTime:null,receivedTime:{seconds:'1792100000',nanos:17}}}}]));
  return projectAuxiliarySnapshot({directory:published,revisionId:'r',projectName:'隔离测试工程',points,readings,alarms:[]});
}
const host=document.getElementById('surface');
const runtime=mountAuxiliarySurface(host,{snapshot:snapshot(),asset:auxiliaryAsset,onVisiblePoints:()=>{}});
function status(){document.getElementById('fixture-status').textContent=`已模拟保存 ${savedCount} 次 · 草稿版本 ${revision} · 目录版本 ${directoryVersion} · 已发布消防回路 ${published.equipment[1].auxiliaryMonitoring.circuit} · 布尔原值 ${value} · ${current?'当前有效':'陈旧'}`;}
function repaint(){runtime.update(snapshot());status();}
globalThis.fetch=async(input,options={})=>{
  const url=new URL(String(input),location.href),common={schemaVersion:1,projectId:'p',revisionId:'d',revisionRowVersion:String(revision)},reply=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}});
  if(url.pathname==='/api/v1/equipment/draft'){
    if(deny){deny=false;return reply({code:'EQUIPMENT_ACCESS_DENIED',message:'测试：设备目录权限已撤销'},403);}
    if(options.method==='PUT'){
      const body=JSON.parse(options.body),errors=validateDirectory(body.directory);
      if(options.headers['X-CSRF-Token']!=='fixture')return reply({message:'CSRF不符'},403);
      if(errors.length)return reply({message:errors.join(' ')},400);
      if(body.expectedRevisionRowVersion!==String(revision)||body.expectedDirectoryRowVersion!==String(directoryVersion))return reply({message:'测试：草稿版本冲突'},409);
      directory=structuredClone(body.directory);revision++;directoryVersion++;savedCount++;status();
      return reply({schemaVersion:1,projectId:'p',revisionId:'d',operationId:body.operationId,directoryRowVersion:String(directoryVersion),revisionRowVersion:String(revision),contentSha256:'0'.repeat(64),replayed:false});
    }
    return reply({...common,rowVersion:String(directoryVersion),directory});
  }
  throw Error(`隔离夹具拒绝未定义请求：${url.pathname}`);
};
function Editor(){const [refresh,setRefresh]=useState(0);return <EquipmentWorkspace context={{projectId:'p',revisionId:'d',actorUserId:'fixture',csrfToken:'fixture',visible:true,editable:true,refreshVersion:refresh,openReference:{equipmentId:'detector'},onChanged:()=>setRefresh(v=>v+1)}}/>;}
createRoot(document.getElementById('editor')).render(<Editor/>);
for(const [label,action] of [
  ['模拟发布测试草稿',()=>{published=structuredClone(directory);repaint();}],
  ['原值false（反向火警）',()=>{value=false;current=true;repaint();}],
  ['原值true（火警恢复）',()=>{value=true;current=true;repaint();}],
  ['输入陈旧',()=>{current=false;repaint();}],
  ['下次目录读取拒绝',()=>{deny=true;}],
  ['仅查看正式运行',()=>{document.getElementById('editor').hidden=true;host.scrollIntoView({block:'start'});}],
  ['打开正式烟感详情',()=>runtime.openDevice('detector')]
]){const button=document.createElement('button');button.textContent=label;button.addEventListener('click',action);document.getElementById('fixture-controls').append(button);}
status();
