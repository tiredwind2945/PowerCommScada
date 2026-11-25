// Isolated fixture of the production v2 frame/runtime and typed projection.
// No backend session, publication or device command is created by this page.
import React,{useEffect,useRef,useState} from 'react';
import {createRoot} from 'react-dom/client';
import {AuxiliaryBusinessFrame} from '../features/auxiliary/v2/AuxiliaryBusinessFrame.jsx';
import {mountAuxiliarySurface} from '../features/auxiliary/v2/runtime.mjs';
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
import {cardTemplateCatalog} from '../features/equipment/card-template-model.mjs';
import styles from '../features/auxiliary/v2/live-surface.css?url';
const points=[],readings={},equipment=[];
for(const [typeId,count] of [['sensor',12],['air',4],['water',3],['smoke',4],['door',4],['infrared',2],['light',6],['pump',2],['oil',2],['sf6',2],['pd',1]]){
 const type=cardTemplateCatalog.find(type=>type.id===typeId&&type.version===2);
 for(let i=0;i<count;i++){
  const id=`${typeId}-${i}`,roles=type.roles,slots=roles.map(role=>({slotId:role.id,name:role.name,unit:role.unit,allowedPointTypes:[role.type==='analog'?'analog':'single_point']}));
  const pointBindings=roles.map(role=>{const pointId=`${id}.${role.id}`;points.push({pointId,metadataRevisionId:'r',sourceStatus:'active',canReadRealtime:true,sources:[{nodeId:'n',channelId:'c',bindingId:pointId,enabled:true}]});
   const analog=role.id==='humidity'?62:role.id==='temperature'?26+i:role.id==='concentration'?.35:role.id==='discharge'?8:24;
   readings[JSON.stringify(['n',pointId])]={confirmed:true,state:{availability:'current',configRevision:'r',point:{value:role.type==='analog'?{kind:'float64',value:analog}:{kind:'singlePoint',value:['remote'].includes(role.id)},quality:{validity:'good',freshness:'fresh',test:false,substituted:false},sourceTime:{seconds:'1795586400',nanos:0},receivedTime:{seconds:'1795586400',nanos:0}}}};
   return {slotId:role.id,pointId};});
  equipment.push({equipmentId:id,stationId:'s',areaId:'area'+i%3,code:id,name:`${type.name} ${i+1}`,category:type.category,configurationStatus:'ready',cardTemplate:{schemaVersion:1,templateId:type.id,version:type.version,roles:roles.map(role=>({roleId:role.id,slotId:role.id,...(role.type==='singlePoint'?{activeValue:true}:{})}))},slots,pointBindings});
 }
}
const directory={projectId:'fixture',stations:[{stationId:'s',name:'隔离核对站',code:'S'}],areas:[0,1,2].map(i=>({areaId:'area'+i,stationId:'s',parentAreaId:'',name:['主控室','设备室','电缆层'][i],code:'A'+i})),equipment};
const snapshot=unknown=>projectAuxiliarySnapshot({directory,revisionId:'r',points,readings:unknown?{}:readings,alarms:unknown?null:[]});
const context={business:'auxiliary',modules:['configuration','monitoring','screens','equipment','alarms','history','control'],workspaces:[{entryPath:'/ops'},{entryPath:'/engineering'},{entryPath:'/diagnostics'}]};
function App(){
 const [checks,setChecks]=useState(null);
 const [appearance,setAppearance]=useState(null);
 const [path,setPath]=useState('/ops'),[view,setView]=useState('setup'),[unknown,setUnknown]=useState(false),[pending,setPending]=useState(false);
 const root=useRef(),page=useRef();
 useEffect(()=>{
  if(path!=='/ops')return;const shadow=root.current.attachShadow({mode:'open'}),link=document.createElement('link'),host=document.createElement('section');link.rel='stylesheet';link.href=styles;host.className='aux-app aux-native';shadow.append(link,host);
  link.onload=()=>{page.current=mountAuxiliarySurface(host,{embeddedShell:true,onAppearance:value=>setAppearance(previous=>JSON.stringify(previous)===JSON.stringify(value)?previous:value),snapshot:snapshot(unknown),asset:name=>new URL('../features/auxiliary/assets/'+name,import.meta.url).href,linkageRuntime:true,onOpenEngineering:()=>setPath('/engineering'),onRendered(host){const map=host.querySelector('[data-aux-overview-root]');if(map&&!map.childNodes.length){map.innerHTML='<p class="empty">隔离夹具 · 此处由正式工程位置组件装配底图</p>';}const control=host.querySelector('[data-aux-control-root]');if(control&&!control.childNodes.length)control.textContent='隔离夹具 · 正式 ControlRuntime 在这里核对已发布动作；不发送设备命令。';}});};
  return()=>{page.current?.destroy();page.current=null;};
 },[path]);
 useEffect(()=>{page.current?.update(snapshot(unknown));},[unknown]);
 function verify(){
  const host=root.current?.shadowRoot?.querySelector('.aux-app'),checks=[];if(!host||!page.current)return;
  const check=(label,pass)=>checks.push({label,pass:!!pass});
  page.current.update(snapshot(false));
  const nav=host.querySelector('.bottom-navigation'),heading=host.querySelector('#v2-overview-title');
  for(let i=0;i<100;i++)page.current.update(snapshot(false));
  check('100次更新保留底栏和概况节点',nav.isConnected&&heading.isConnected);
  page.current.openDevice('light-0');const control=host.querySelector('[data-aux-control-root]'),content=control?.firstChild;
  for(let i=0;i<20;i++)page.current.update(snapshot(false));
  check('设备控制宿主跨刷新保留',control?.isConnected&&control.firstChild===content);
  host.querySelector('[data-action="close"]').click();
  check('关闭设备清理控制宿主',!host.querySelector('[data-aux-control-root]'));
  page.current.update(snapshot(true));
  check('未知告警不显示零条成功',host.querySelector('[data-health-pending]').disabled&&host.querySelector('.station-alarm-panel').textContent.includes('待同步'));
  check('未知设备动作禁用',Array.from(host.querySelectorAll('[data-device-control]')).every(button=>button.disabled));
  page.current.update(snapshot(false));
  host.querySelector('[data-view="monitoring"]').click();
  check('在线监测保持独立导航',host.querySelector('h1').textContent==='在线监测');
  host.querySelector('[data-view="overview"]').click();
  check('目录和设备数保持',host.querySelector('.v2-overview-metrics').textContent.includes('42'));
  setChecks(checks);
 }
 const navigation=Object.fromEntries(['setup','overview','equipment','placement','screens','alarms','control','forwarding','publication','users'].map(id=>[id,{disabled:pending&&id!==view,hidden:false}]));
 return <div className="pc-app-shell" data-auxiliary-v2="true"><AuxiliaryBusinessFrame context={context} path={path} session={{user:{username:'隔离核对员'}}} appearance={appearance} onRuntimeAction={action=>root.current?.shadowRoot?.querySelector(`[data-action="${action}"]`)?.click()} state={{engineeringView:view,pending,navigation}} onAction={action=>{if(pending&&action.view!==view)return;setPath('/'+action.workspace);if(action.view)setView(action.view);}}>
  {path==='/ops'?<div ref={root} className="aux-prototype-host"/>:<section className="scada-workspace"><div className="cfg-heading"><div className="cfg-breadcrumb">工程配置 / 隔离核对</div><h1>{view}</h1></div><div className="cfg-versionbar"><div><span>工程草稿</span><strong>隔离夹具</strong></div><div><span>已发布</span><strong>未连接服务</strong></div><div><span>实际生效</span><strong>待核验</strong></div></div><p>此页核对复制的 v2 配置布局；实际工程由同位置的正式控制器装配。</p><button className="button" onClick={()=>setPending(value=>!value)}>切换未保存编辑</button></section>}
 </AuxiliaryBusinessFrame><button id="fixture-checks" onClick={verify} style={{position:'fixed',bottom:0,left:220,zIndex:1000}}>运行界面回归</button>{checks&&<output id="fixture-result" data-passed={String(checks.every(item=>item.pass))} style={{position:'fixed',top:72,left:12,zIndex:1000,background:'white'}}>{checks.map(item=>(item.pass?'通过：':'失败：')+item.label).join(' · ')}</output>}<button id="fixture-unknown" onClick={()=>setUnknown(value=>!value)} style={{position:'fixed',bottom:0,left:0,zIndex:1000}}>隔离夹具：切换未知数据</button></div>;
}
createRoot(document.getElementById('root')).render(<App/>);
