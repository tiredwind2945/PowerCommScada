import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {EquipmentWorkspace} from '../workspaces/engineering/EquipmentWorkspace.jsx';
import {createMonitoring} from '../features/auxiliary/monitoring.mjs';
import {defaultClientSettings} from '@powercomm/channel-ui/model';
import {validateDirectory} from '../features/equipment/model.mjs';
let revision='9007199254740993',directoryVersion='1',deny='',conflict=false,delay=false,delayMs=3500,saves=0,pointReads=0,channelReads=0;
const directory={schemaVersion:1,projectId:'p',stations:[{stationId:'s',name:'联调测试站',code:'',description:''},{stationId:'s2',name:'备用站',code:'',description:''}],areas:[{areaId:'z',stationId:'s',parentAreaId:'',type:'general',name:'业务防火区',code:'',description:'',sortOrder:0}],equipment:[]};
for(let i=0;i<13;i++){
 const id=`device-${String(i).padStart(2,'0')}`,profile=i===0?'fireController':i===2?'camera':i===12?'gis':'fireDevice',role=i===2?'online':i===12?'pressure':'fire';
 const m={...createMonitoring(profile),signals:[{role,slotId:'raw',...(i===12?{}:{activeValue:false})}]};
 if(profile==='fireDevice')Object.assign(m,{controllerEquipmentId:'device-00',circuit:'L-1',zoneAreaId:'z',relatedEquipmentIds:['device-02']});
 directory.equipment.push({equipmentId:id,stationId:i===12?'s2':'s',areaId:i===12?'':'z',name:i===0?'消防主机':i===2?'视频源':i===12?'GIS监测':'同名烟感',category:'general',code:id,description:'',configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots:[{slotId:'raw',name:'原始信号',allowedPointTypes:[i===12?'analog':'single_point'],unit:i===12?'MPa':'',required:false}],pointBindings:[{bindingId:id+'-binding',slotId:'raw',pointId:`point-${String(i).padStart(2,'0')}`}],auxiliaryMonitoring:m});
}
// Pending topology is allowed to be incomplete; the report must not call it checked.
directory.equipment[1].configurationStatus='pending';directory.equipment[1].auxiliaryMonitoring.circuit='';
const points=directory.equipment.map((e,i)=>({pointId:e.pointBindings[0].pointId,name:i===1?'<img src=x onerror=alert(1)>':'原始量测',type:i===12?'analog':'single_point',unit:i===12?'MPa':'',rowVersion:'1',iec104Inputs:[{bindingId:`input-${i}`,channelId:i===12?'channel-b':'channel-a',ioa:100+i,typeId:i===12?13:1,enabled:true}],historyPolicy:null}));
const channels=['a','b'].map((id,i)=>({channelId:`channel-${id}`,nodeId:'node-1',protocolId:'iec104',role:'acquisition',enabled:i===0,rowVersion:'1',iec104Client:{...defaultClientSettings(),remoteAddress:'127.0.0.1'}}));
const stats=document.getElementById('fixture-status');function status(){stats.textContent=`保存 ${saves} · 点表请求 ${pointReads} · 通道请求 ${channelReads} · ${delay?'点表延迟':''}`;}
globalThis.fetch=async(input,options={})=>{
 const url=new URL(String(input),location.href),reply=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}}),common={projectId:'p',revisionId:'d',revisionRowVersion:revision};
 if(url.pathname==='/api/v1/equipment/draft'){
   if(options.method==='PUT'){
     const body=JSON.parse(options.body),errors=validateDirectory(body.directory);if(errors.length)return reply({message:errors.join(' ')},400);
     if(body.expectedRevisionRowVersion!==revision||body.expectedDirectoryRowVersion!==directoryVersion)return reply({message:'版本冲突'},409);
     Object.assign(directory,structuredClone(body.directory));revision=String(BigInt(revision)+1n);directoryVersion=String(BigInt(directoryVersion)+1n);saves++;status();
     return reply({schemaVersion:1,projectId:'p',revisionId:'d',operationId:body.operationId,directoryRowVersion:directoryVersion,revisionRowVersion:revision,contentSha256:'a'.repeat(64),replayed:false});
   }
   return reply({...common,schemaVersion:1,rowVersion:directoryVersion,directory:structuredClone(directory)});
 }
 if(url.pathname==='/api/v1/draft-points/list'){
   pointReads++;status();if(delay)await new Promise((resolve,reject)=>{const timer=setTimeout(resolve,delayMs);options.signal?.addEventListener('abort',()=>{clearTimeout(timer);reject(new DOMException('Aborted','AbortError'));},{once:true});});
   if(deny==='points'){deny='';return reply({message:'测试：点表读取权限已撤销'},403);}
   const after=url.searchParams.get('afterPointId')||'',rows=points.filter(p=>p.pointId>after).slice(0,7),next=points.some(p=>p.pointId>rows.at(-1)?.pointId)?rows.at(-1).pointId:null;
   if(conflict&&after){conflict=false;return reply({...common,schemaVersion:'1',revisionRowVersion:String(BigInt(revision)+1n),points:rows,nextAfterPointId:next});}
   return reply({...common,schemaVersion:'1',points:rows,nextAfterPointId:next});
 }
 if(url.pathname==='/api/v1/draft-channels/list'){
   channelReads++;status();if(deny==='channels'){deny='';return reply({message:'测试：通道读取权限已撤销'},403);}
   const after=url.searchParams.get('afterChannelId')||'',rows=channels.filter(c=>c.channelId>after).slice(0,1),next=channels.some(c=>c.channelId>rows.at(-1)?.channelId)?rows.at(-1).channelId:null;
   return reply({...common,schemaVersion:'1',channels:rows,nextAfterChannelId:next});
 }
 throw Error(`夹具拒绝未定义请求 ${url.pathname}`);
};
function Fixture(){const [visible,setVisible]=useState(true),[refresh,setRefresh]=useState(0);return <><div className="fixture-controls"><button onClick={()=>{deny='channels';}}>下次通道读取撤权</button><button onClick={()=>{conflict=true;}}>下次点表分页版本冲突</button><button onClick={()=>{delay=!delay;delayMs=3500;status();}}>切换点表延迟</button><button onClick={()=>{delay=true;delayMs=35000;status();}}>下次点表单请求超时</button><button onClick={()=>{delay=true;delayMs=11000;status();}}>下次核验总超时</button><button onClick={()=>setVisible(v=>!v)}>切换编辑器可见</button><button onClick={()=>setRefresh(v=>v+1)}>刷新编辑上下文</button></div><div hidden={!visible}><EquipmentWorkspace context={{projectId:'p',revisionId:'d',actorUserId:'fixture',csrfToken:'fixture',editable:true,visible,refreshVersion:refresh,openReference:{equipmentId:'device-01'}}}/></div></>;}
const root=createRoot(document.getElementById('editor'));root.render(<Fixture/>);status();
if(import.meta.hot)import.meta.hot.dispose(()=>root.unmount());
