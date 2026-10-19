import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {AuxiliaryView} from '../features/auxiliary/AuxiliaryView.jsx';
import {AlarmCoverage} from '../features/alarms/AlarmCoverage.jsx';
import {createMonitoring} from '../features/auxiliary/monitoring.mjs';

let denied=false,revision='r',slow=false,requestCount=0;
const quality={validity:'good',freshness:'fresh',test:false,substituted:false,raw:{protocol:'iec104',bits:'0'}};
const directory={schemaVersion:1,projectId:'p',stations:[{stationId:'s',name:'SOE 隔离测试站',code:'TEST',description:''}],areas:[],equipment:[]};
for(const [equipmentId,name,profileId,role,activeValue] of [['detector','消防主机1','fireController','fire',false],['camera','视频源1','camera','online',true]]){
  directory.equipment.push({equipmentId,stationId:'s',areaId:'',name,category:'general',code:equipmentId,description:'仅测试窗口内存数据',configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots:[{slotId:'slot',name:'现场原名',allowedPointTypes:['single_point'],unit:'',required:false}],pointBindings:[{bindingId:`equipment-${equipmentId}`,slotId:'slot',pointId:`point-${equipmentId}`}],auxiliaryMonitoring:{...createMonitoring(profileId),signals:[{role,slotId:'slot',activeValue}]}});
}
const points=directory.equipment.map(device=>({pointId:`point-${device.equipmentId}`,name:device.name,unit:'',valueKind:'single_point',metadataRevisionId:'r',metadataUnavailable:false,sourceStatus:'active',sources:[{nodeId:'n',channelId:'c',bindingId:`input-${device.equipmentId}`,enabled:true}],canReadRealtime:true,canReadHistory:true,historySources:['events']}));
const readings=Object.fromEntries(points.map(point=>[JSON.stringify(['n',point.pointId]),{confirmed:true,state:{configRevision:'r',availability:'current',point:{value:{kind:'singlePoint',value:false},quality,sourceTime:null,receivedTime:{seconds:String(Math.floor(Date.now()/1000)),nanos:17}}}}]));
const reply=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}});
function status(){document.getElementById('request-count').textContent=`内存请求 ${requestCount} 次 · ${denied?'已撤销历史权限':'历史权限有效'} · 目录修订 ${revision}`;}
globalThis.fetch=async(input,options={})=>{
  const url=new URL(String(input),location.href);requestCount++;status();
  if(slow&&url.pathname.startsWith('/api/v1/history/'))await new Promise((resolve,reject)=>{const timer=setTimeout(resolve,1500);options.signal?.addEventListener('abort',()=>{clearTimeout(timer);reject(new DOMException('中止','AbortError'));},{once:true});});
  if(url.pathname==='/api/v1/runtime/catalog/points')return denied?reply({message:'测试：历史读取权限已撤销'},403):reply({schemaVersion:1,purpose:'history',projectId:'p',activeRevisionId:revision,points:points.filter(point=>point.pointId===url.searchParams.get('exactPointId')),nextAfterPointId:null});
  if(url.pathname==='/api/v1/history/events'){
    if(denied)return reply({message:'测试：历史读取权限已撤销'},403);
    const pointId=url.searchParams.get('pointId'),point=points.find(point=>point.pointId===pointId),from={seconds:url.searchParams.get('fromSeconds'),nanos:Number(url.searchParams.get('fromNanos'))},through={seconds:url.searchParams.get('throughSeconds'),nanos:Number(url.searchParams.get('throughNanos'))};
    const later=url.searchParams.has('afterSequence'),start=Number(from.seconds)+2;
    const rows=(later?[4]:[1,2,3]).map(i=>({projectId:'p',nodeId:'n',streamId:'stream',event:{eventId:`${pointId}-event-${i}`,eventKind:'pointTransition',pointId,bindingId:point.sources[0].bindingId,channelId:'c',sourceGeneration:'1',sequence:String(i),sourceEventId:i===2?'<img src=x onerror=alert(1)>':null,sourceSequence:null,effectiveConfigRevision:i===3?'old-r':'r',origin:i===3?'replay':'live',value:{kind:'singlePoint',value:i===2},quality:i===2?{...quality,validity:'bad',freshness:'stale'}:quality,sourceTime:i===2?{seconds:String(start-10),nanos:17000000,precision:'millisecond',trust:'untrusted'}:null,receivedTime:{seconds:String(start),nanos:i}}}));
    return reply({schemaVersion:1,projectId:'p',pointId,from,through,truncated:!later,samples:rows,nextAfter:later?null:{...rows.at(-1).event.receivedTime,nodeId:'n',streamId:'stream',sequence:'3'}});
  }
  if(url.pathname==='/api/v1/equipment/draft')return reply({schemaVersion:1,projectId:'p',revisionId:'d',revisionRowVersion:'1',rowVersion:'1',directory});
  if(url.pathname==='/api/v1/alarms/draft')return reply({schemaVersion:1,projectId:'p',revisionId:'d',revisionRowVersion:'1',rules:[]});
  // Screens are deliberately unavailable in this isolated test; no remote image
  // or runtime service is contacted by the location components.
  return reply({message:'隔离夹具未配置此只读接口'},403);
};
function App(){
  const [refresh,setRefresh]=useState(0),[preview,setPreview]=useState(false),[generation,setGeneration]=useState(0);
  const liveReadings=Object.fromEntries(Object.entries(readings).map(([key,reading])=>[key,{...reading,state:{...reading.state,point:{...reading.state.point,value:{kind:'singlePoint',value:!!(generation%2)}}}}]));
  const props={directory,revisionId:'r',projectName:'第三批事件验证',points,readings:liveReadings,alarms:[],refreshVersion:refresh,onSessionExpired:()=>{document.getElementById('session-status').textContent='会话失效';},openReference:{projectId:'p',revisionId:'r',equipmentId:'detector'}};
  return <><header className="fixture"><h1>设备 SOE 与专用告警隔离验证</h1><p>正式 AuxiliaryView（含 Shadow DOM/React 插槽）与内存 API；无数据库、现场或外部平台连接。</p>
    <button onClick={()=>{denied=!denied;status();}}>切换历史撤权</button><button onClick={()=>{revision=revision==='r'?'new-r':'r';status();}}>切换目录修订</button><button onClick={()=>{slow=!slow;}}>切换延迟响应</button><button onClick={()=>setRefresh(value=>value+1)}>刷新事件上下文</button><button onClick={()=>setPreview(value=>!value)}>切换草稿预览</button><button onClick={()=>setGeneration(value=>value+1)}>刷新实时量测</button><p id="request-count"/><p id="session-status"/></header>
    <div id="coverage"><AlarmCoverage context={{projectId:'p',revisionId:'d',visible:true,refreshVersion:refresh}} revisionRowVersion="1" locked={false} canCreate={false} onSelect={()=>{}} onCreate={()=>{}}/></div>
    <div id="surface"><AuxiliaryView {...props} preview={preview}/></div></>;
}
createRoot(document.getElementById('root')).render(<App/>);
