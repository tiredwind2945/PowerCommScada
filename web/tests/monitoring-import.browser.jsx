import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {EquipmentWorkspace} from '../workspaces/engineering/EquipmentWorkspace.jsx';
import {defaultClientSettings} from '@powercomm/channel-ui/model';
import {validateDirectory} from '../features/equipment/model.mjs';
let revision='9007199254740993',directoryVersion='1',writes=0,reads=0,deny=false;
const directory={schemaVersion:1,projectId:'p',stations:[{stationId:'s',name:'接入联调测试站',code:'',description:''}],areas:[{areaId:'z',stationId:'s',parentAreaId:'',type:'general',name:'业务防火区',code:'',description:'',sortOrder:0}],equipment:[]};
for(let i=0;i<3;i++){
 const id=['controller','detector','camera'][i];
 directory.equipment.push({equipmentId:id,stationId:'s',areaId:'z',name:i===0?'消防主机':i===1?'同名烟感':'视频源',category:'general',code:id,description:'保留原设备说明',configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots:[{slotId:'raw',name:'原始信号',allowedPointTypes:['single_point'],unit:'',required:false}],pointBindings:[{bindingId:id+'-binding',slotId:'raw',pointId:id+'-point'}]});
}
if(new URLSearchParams(location.search).has('paging'))for(let i=0;i<10;i++){const id=`spare-${String(i).padStart(2,'0')}`,device=structuredClone(directory.equipment[1]);Object.assign(device,{equipmentId:id,name:'同名备用设备',code:id,pointBindings:[{bindingId:id+'-binding',slotId:'raw',pointId:id+'-point'}]});directory.equipment.push(device);}
const published=structuredClone(directory),points=[...directory.equipment.map(e=>({pointId:e.equipmentId+'-point',name:'原始量测',type:'single_point',unit:'',rowVersion:'1',iec104Inputs:[{bindingId:e.equipmentId+'-input',channelId:'channel',ioa:100+directory.equipment.indexOf(e),typeId:1,enabled:true}],historyPolicy:null})),{pointId:'extra-fault',name:'主机故障输入',type:'single_point',unit:'',rowVersion:'1',iec104Inputs:[{bindingId:'extra-input',channelId:'channel',ioa:103,typeId:1,enabled:true}],historyPolicy:null}].sort((a,b)=>a.pointId<b.pointId?-1:1);
const channel={channelId:'channel',nodeId:'node',protocolId:'iec104',role:'acquisition',enabled:true,rowVersion:'1',iec104Client:{...defaultClientSettings(),remoteAddress:'127.0.0.1'}};
function status(){document.getElementById('fixture-status').textContent=`保存请求 ${writes} · 读取 ${reads} · 服务端草稿专用设备 ${directory.equipment.filter(e=>e.auxiliaryMonitoring).length} · 运行专用设备 ${published.equipment.filter(e=>e.auxiliaryMonitoring).length}`;}
globalThis.fetch=async(input,options={})=>{
 const url=new URL(String(input),location.href),reply=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}}),common={projectId:'p',revisionId:'d',revisionRowVersion:revision};reads++;status();
 if(url.pathname==='/api/v1/equipment/draft'){
  if(options.method==='PUT'){
   const body=JSON.parse(options.body),errors=validateDirectory(body.directory);if(errors.length)return reply({message:errors.join(' ')},400);
   if(body.expectedRevisionRowVersion!==revision||body.expectedDirectoryRowVersion!==directoryVersion)return reply({message:'版本冲突'},409);
   if(options.headers['X-CSRF-Token']!=='fixture')return reply({message:'CSRF错误'},403);
   Object.assign(directory,structuredClone(body.directory));revision=String(BigInt(revision)+1n);directoryVersion=String(BigInt(directoryVersion)+1n);writes++;status();
   return reply({schemaVersion:1,projectId:'p',revisionId:'d',operationId:body.operationId,directoryRowVersion:directoryVersion,revisionRowVersion:revision,contentSha256:'a'.repeat(64),replayed:false});
  }
  return reply({...common,schemaVersion:1,rowVersion:directoryVersion,directory:structuredClone(directory)});
 }
 if(url.pathname==='/api/v1/draft-points/list')return reply({...common,schemaVersion:'1',points,nextAfterPointId:null});
 if(url.pathname==='/api/v1/draft-channels/list'){
  if(deny){deny=false;return reply({message:'测试：读取权限已撤销'},403);}
  return reply({...common,schemaVersion:'1',channels:[channel],nextAfterChannelId:null});
 }
 throw Error(`隔离夹具拒绝未定义请求 ${url.pathname}`);
};
function Fixture(){const [visible,setVisible]=useState(true),[actor,setActor]=useState('fixture'),[epoch,setEpoch]=useState(1),[editable,setEditable]=useState(true);return <><div className="fixture-controls"><button onClick={()=>{deny=true;}}>下次核验撤权</button><button onClick={()=>setVisible(v=>!v)}>切换可见</button><button onClick={()=>setEditable(v=>!v)}>切换只读</button><button onClick={()=>{setActor(a=>a==='fixture'?'second':'fixture');setEpoch(v=>v+1);}}>切换操作者</button><button onClick={()=>setEpoch(v=>v+1)}>刷新授权上下文</button></div><div hidden={!visible}><EquipmentWorkspace context={{projectId:'p',revisionId:'d',actorUserId:actor,epoch,csrfToken:'fixture',editable,visible,openReference:{equipmentId:'detector'}}}/></div></>;}
const root=createRoot(document.getElementById('editor'));root.render(<Fixture/>);status();if(import.meta.hot)import.meta.hot.dispose(()=>root.unmount());
