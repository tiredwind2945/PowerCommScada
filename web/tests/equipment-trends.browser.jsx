import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {AuxiliaryView} from '../features/auxiliary/AuxiliaryView.jsx';
import {createMonitoring,monitoringProfile} from '../features/auxiliary/monitoring.mjs';

let denied=false,revision='r',slow=false,requestCount=0,truncated=false;
const quality={validity:'good',freshness:'fresh',test:false,substituted:false,raw:{protocol:'iec104',bits:'0'}};
const directory={schemaVersion:1,projectId:'p',stations:[{stationId:'s',name:'专业监测隔离站',code:'TEST',description:''}],areas:[],equipment:[]};
for(const [equipmentId,name,profileId,roles] of [['transformer','主变监测1','transformer',['oilTemperature','hydrogen','acetylene','ironCurrent']],['arrester','避雷器1','arrester',['leakageCurrent','dischargeCount']]]){
  const profile=monitoringProfile(profileId);
  directory.equipment.push({equipmentId,stationId:'s',areaId:'',name,category:'general',code:equipmentId,description:'隔离窗口内存专业量测数据',configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots:roles.map(id=>{const role=profile.roles.find(role=>role.id===id);return {slotId:id,name:'现场_'+id,allowedPointTypes:role.types,unit:role.units[0],required:false};}),pointBindings:roles.map(id=>({bindingId:`eq-${equipmentId}-${id}`,slotId:id,pointId:`${equipmentId}-${id}`})),auxiliaryMonitoring:{...createMonitoring(profileId),signals:roles.map(id=>({role:id,slotId:id}))}});
}
const points=directory.equipment.flatMap(device=>device.slots.map(slot=>({pointId:`${device.equipmentId}-${slot.slotId}`,name:slot.name,unit:slot.unit,valueKind:slot.allowedPointTypes[0],metadataRevisionId:'r',metadataUnavailable:false,sourceStatus:'active',sources:[{nodeId:'n',channelId:'c',bindingId:`input-${device.equipmentId}-${slot.slotId}`,enabled:true}],canReadRealtime:true,canReadHistory:true,historySources:['realtime']})));
const valueFor=(point,i)=>point.valueKind==='counter'?{kind:'uint64',value:String(18446744073709551612n+BigInt(i%4))}:point.pointId.endsWith('ironCurrent')?{kind:'decimal',coefficient:String(i+1),scale:18}:{kind:'float64',value:point.pointId.endsWith('oilTemperature')?30.5+i*.5:4+i*.25};
const readings=Object.fromEntries(points.map(point=>[JSON.stringify(['n',point.pointId]),{confirmed:true,state:{configRevision:'r',availability:'current',point:{value:valueFor(point,1),quality,sourceTime:null,receivedTime:{seconds:String(Math.floor(Date.now()/1000)),nanos:17}}}}]));
const reply=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}});
function status(){document.getElementById('fixture-status').textContent=`内存请求 ${requestCount} 次 · ${denied?'量测权限已撤销':'量测权限有效'} · 目录修订 ${revision}`;}
globalThis.fetch=async(input,options={})=>{
  const url=new URL(String(input),location.href);requestCount++;status();
  if(slow&&url.pathname==='/api/v1/history/trends')await new Promise((resolve,reject)=>{const timer=setTimeout(resolve,1500);options.signal?.addEventListener('abort',()=>{clearTimeout(timer);reject(new DOMException('中止','AbortError'));},{once:true});});
  if(url.pathname==='/api/v1/runtime/catalog/points')return denied?reply({message:'测试：所选量测历史权限已撤销'},403):reply({schemaVersion:1,purpose:'history',projectId:'p',activeRevisionId:revision,points:points.filter(point=>point.pointId===url.searchParams.get('exactPointId')),nextAfterPointId:null});
  if(url.pathname==='/api/v1/history/trends'){
    if(denied)return reply({message:'测试：所选量测历史权限已撤销'},403);
    const ids=url.searchParams.get('pointIds').split(','),limit=Math.floor(100/ids.length),from={seconds:url.searchParams.get('fromSeconds'),nanos:Number(url.searchParams.get('fromNanos'))},through={seconds:url.searchParams.get('throughSeconds'),nanos:Number(url.searchParams.get('throughNanos'))};
    return reply({schemaVersion:1,projectId:'p',from,through,requestedMaxSamples:100,limitPerPoint:limit,sampling:'raw',series:ids.map(pointId=>{
      const point=points.find(point=>point.pointId===pointId),count=truncated?limit:4;
      return {pointId,truncated,samples:Array.from({length:count},(_,i)=>({nodeId:'n',instanceId:'instance',streamId:'stream',sessionEpoch:'1',sequence:String(i+1),configRevision:i===2?'old-r':'r',point:{pointId,bindingId:point.sources[0].bindingId,channelId:'c',sourceGeneration:'1',value:valueFor(point,i),quality:i===3?{...quality,validity:'bad',freshness:'stale'}:quality,sourceTime:i===1?{seconds:String(Number(from.seconds)+9),nanos:17,precision:'nanosecond',trust:'untrusted'}:null,receivedTime:{seconds:String(Number(from.seconds)+10+i*10),nanos:i}}}))};
    })});
  }
  return reply({message:'隔离夹具未配置此只读接口'},403);
};
function App(){
  const [refresh,setRefresh]=useState(0),[preview,setPreview]=useState(false),[generation,setGeneration]=useState(0);
  const live=Object.fromEntries(Object.entries(readings).map(([key,reading])=>[key,{...reading,state:{...reading.state,point:{...reading.state.point,receivedTime:{...reading.state.point.receivedTime,nanos:generation}}}}]));
  return <><header className="fixture"><h1>专业量测趋势隔离验证</h1><p>正式设备详情与量测趋势组件、内存API；无数据库、现场或第三方平台连接。两种单位独立绘图，原始数值保持精度。</p><button onClick={()=>{denied=!denied;status();}}>切换量测撤权</button><button onClick={()=>{revision=revision==='r'?'new-r':'r';status();}}>切换目录修订</button><button onClick={()=>{slow=!slow;}}>切换延迟响应</button><button onClick={()=>{truncated=!truncated;}}>切换截断数据</button><button onClick={()=>setGeneration(value=>value+1)}>刷新实时量测</button><button onClick={()=>setRefresh(value=>value+1)}>刷新历史上下文</button><button onClick={()=>setPreview(value=>!value)}>切换草稿预览</button><p id="fixture-status"/></header>
    <div id="surface"><AuxiliaryView directory={directory} revisionId="r" projectName="第三批专业趋势验证" points={points} readings={live} alarms={[]} preview={preview} refreshVersion={refresh} openReference={{projectId:'p',revisionId:'r',equipmentId:'transformer'}}/></div></>;
}
createRoot(document.getElementById('root')).render(<App/>);
