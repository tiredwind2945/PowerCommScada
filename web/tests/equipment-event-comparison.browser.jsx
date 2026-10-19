import React,{useMemo,useState} from 'react';
import {createRoot} from 'react-dom/client';
import {AuxiliaryView} from '../features/auxiliary/AuxiliaryView.jsx';
import {createMonitoring} from '../features/auxiliary/monitoring.mjs';
let denied=false,revision='r',slow=false,truncated=false,missingPolicy=false,requestCount=0,eventRequests=0,abortedRequests=0;
const quality={validity:'good',freshness:'fresh',test:false,substituted:false,raw:{protocol:'iec104',bits:'18446744073709551615'}};
const directory={schemaVersion:1,projectId:'p',stations:[{stationId:'s',name:'多信号记录隔离站',code:'TEST',description:''}],areas:[{areaId:'z',stationId:'s',parentAreaId:'',name:'测试业务防区',type:'general',code:'',description:'',sortOrder:0}],equipment:[]};
for(const [equipmentId,name,profileId,roles] of [['controller','消防主机1','fireController',['fire','fault','started','feedback']],['door','门禁监视1','access',['open','locked']]])directory.equipment.push({equipmentId,stationId:'s',areaId:'z',name,category:'general',code:equipmentId,description:'隔离内存目录和已保存事件，非现场过程证明',configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots:roles.map(role=>({slotId:role,name:'原始_'+role,allowedPointTypes:['single_point'],unit:'',required:false})),pointBindings:roles.map(role=>({bindingId:equipmentId+'-'+role+'-binding',slotId:role,pointId:equipmentId+'-'+role})),auxiliaryMonitoring:{...createMonitoring(profileId),...(profileId==='access'?{zoneAreaId:'z'}:{}),signals:roles.map(role=>({role,slotId:role,activeValue:role!=='fire'}))}});
const points=directory.equipment.flatMap(device=>device.slots.map(slot=>({pointId:device.equipmentId+'-'+slot.slotId,name:device.name+' '+slot.name,unit:'',valueKind:'single_point',metadataRevisionId:'r',metadataUnavailable:false,sourceStatus:'active',sources:[{nodeId:'n',channelId:'c',bindingId:device.equipmentId+'-'+slot.slotId+'-input',enabled:true}],canReadRealtime:true,canReadHistory:true,historySources:['events']})));
const reply=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}});
function status(){const el=document.getElementById('fixture-status');if(el)el.textContent=`请求${requestCount}次 · 事件请求${eventRequests}次 · 已中止${abortedRequests}次 · ${denied?'反馈点失权':'权限有效'} · 修订${revision}`;}
globalThis.fetch=async(input,options={})=>{
 const url=new URL(String(input),location.href);requestCount++;status();
 if(url.pathname==='/api/v1/runtime/catalog/points'){
  const pointId=url.searchParams.get('exactPointId');if(denied&&pointId==='controller-feedback')return reply({message:'测试：反馈角色历史权限已撤销'},403);
  return reply({schemaVersion:1,purpose:'history',projectId:'p',activeRevisionId:revision,points:points.filter(point=>point.pointId===pointId).map(point=>({...point,historySources:missingPolicy&&pointId==='controller-feedback'?['realtime']:['events']})),nextAfterPointId:null});
 }
 if(url.pathname==='/api/v1/history/events'){
  eventRequests++;status();
  if(slow)await new Promise((resolve,reject)=>{const timer=setTimeout(resolve,1500);options.signal?.addEventListener('abort',()=>{clearTimeout(timer);abortedRequests++;status();reject(new DOMException('aborted','AbortError'));},{once:true});});
  const pointId=url.searchParams.get('pointId'),index=points.findIndex(point=>point.pointId===pointId),from={seconds:url.searchParams.get('fromSeconds'),nanos:Number(url.searchParams.get('fromNanos'))},through={seconds:url.searchParams.get('throughSeconds'),nanos:Number(url.searchParams.get('throughNanos'))},after=url.searchParams.get('afterSequence'),limit=Number(url.searchParams.get('limit'));
  const samples=Array.from({length:truncated?limit:4},(_,i)=>({projectId:'p',nodeId:'n',streamId:'event-stream',event:{eventId:pointId+'-'+(after?'next-':'')+i,eventKind:'pointTransition',pointId,bindingId:pointId+'-input',channelId:'c',sourceGeneration:'18446744073709551615',sequence:after?String(BigInt(after)+BigInt(i+1)*10n+BigInt(index)):String(9007199254740992n+BigInt(i*10+index)),sourceEventId:'native-'+pointId+'-'+i,sourceSequence:'18446744073709551615',effectiveConfigRevision:i===2?'old-r':'r',origin:i===1?'replay':'live',value:{kind:'singlePoint',value:i%2===1},quality:i===3?{...quality,validity:'bad',freshness:'stale'}:quality,sourceTime:i===1?{seconds:String(Number(from.seconds)+9),nanos:9000000,precision:'millisecond',trust:'untrusted'}:null,receivedTime:{seconds:after?String(Number(url.searchParams.get('afterSeconds'))+i+1):String(Number(from.seconds)+10+i),nanos:17}}}));
  const more=truncated&&!after,tail=samples.at(-1);return reply({schemaVersion:1,projectId:'p',pointId,from,through,samples,truncated:more,nextAfter:more?{...tail.event.receivedTime,nodeId:tail.nodeId,streamId:tail.streamId,sequence:tail.event.sequence}:null});
 }
 return reply({message:'隔离夹具未配置此只读接口'},403);
};
function App(){
 const [generation,setGeneration]=useState(0),[preview,setPreview]=useState(false),[equipmentId,setEquipmentId]=useState('controller');
 const readings=useMemo(()=>Object.fromEntries(points.map(point=>[JSON.stringify(['n',point.pointId]),{confirmed:true,state:{configRevision:'r',availability:'current',point:{value:{kind:'singlePoint',value:false},quality,sourceTime:null,receivedTime:{seconds:'1792100000',nanos:generation}}}}])),[generation]);
 return <><header className="fixture"><strong>正式多信号 SOE 隔离验证</strong><span>正式组件、内存API；无设备、数据库或第三方连接。</span><button onClick={()=>{denied=!denied;status();}}>切换反馈点撤权</button><button onClick={()=>{revision=revision==='r'?'new-r':'r';status();}}>切换目录修订</button><button onClick={()=>{slow=!slow;}}>切换响应延迟</button><button onClick={()=>{truncated=!truncated;}}>切换截断数据</button><button onClick={()=>{missingPolicy=!missingPolicy;}}>切换缺事件策略</button><button onClick={()=>setGeneration(value=>value+1)}>刷新实时点值</button><button onClick={()=>setEquipmentId(value=>value==='controller'?'door':'controller')}>切换设备</button><button onClick={()=>setPreview(value=>!value)}>切换草稿预览</button><span role="status" id="fixture-status"/></header><div id="surface"><AuxiliaryView key={equipmentId} directory={directory} revisionId="r" projectName="第三批多信号事件对照验证" points={points} readings={readings} alarms={[]} preview={preview} openReference={{projectId:'p',revisionId:'r',equipmentId}}/></div></>;
}
createRoot(document.getElementById('root')).render(<App/>);
