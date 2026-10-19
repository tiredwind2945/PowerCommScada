import React,{useMemo,useState} from 'react';
import {createRoot} from 'react-dom/client';
import {AuxiliaryView} from '../features/auxiliary/AuxiliaryView.jsx';
import {createRule,withSeverity} from '../features/alarms/model.mjs';
import {monitoringLinksFixture} from './monitoring-links-fixture.mjs';
const base=monitoringLinksFixture();
const alarm={rule:{...withSeverity(createRule('p','r'),'major'),nodeId:'n',ruleId:'fire1-alarm',pointId:'fire1-fire',bindingId:'fire1-fire-input',channelId:'c',booleanValue:false,guidance:'隔离夹具告警，用于关联入口验证'},state:{synchronized:true,indeterminate:false,active:true,acknowledged:true}};
globalThis.fetch=async()=>new Response(JSON.stringify({message:'隔离夹具未配置底图或历史接口'}),{status:403,headers:{'Content-Type':'application/json'}});
function App(){
 const [directory,setDirectory]=useState(base.directory),[visible,setVisible]=useState([]),[denied,setDenied]=useState(false),[stale,setStale]=useState(false),[preview,setPreview]=useState(false),[generation,setGeneration]=useState(0);
 const readings=useMemo(()=>Object.fromEntries(Object.entries(base.readings).filter(([key,reading])=>!denied&&visible.includes(JSON.parse(key)[1])).map(([key,reading])=>{
  const changed=stale&&key.includes('camera2'),value=structuredClone(reading);value.state.point.receivedTime.nanos=generation;
  if(changed){value.confirmed=false;value.state.availability='stale';value.state.point.quality.freshness='stale';}return [key,value];
 })),[visible,denied,stale,generation]);
 return <><header className="fixture"><strong>正式视频／巡视关联监视隔离验证</strong><span>内存目录/点流，无媒体或第三方连接。</span><button onClick={()=>setDenied(value=>!value)}>切换点集撤权</button><button onClick={()=>setStale(value=>!value)}>切换视频源陈旧</button><button onClick={()=>setGeneration(value=>value+1)}>刷新实时点值</button><button onClick={()=>setDirectory(old=>{const next=structuredClone(old);next.equipment[0].auxiliaryMonitoring.relatedEquipmentIds.shift();return next;})}>模拟关系移除</button><button onClick={()=>setDirectory(structuredClone(base.directory))}>恢复原关系</button><button onClick={()=>setPreview(value=>!value)}>切换草稿预览</button><span id="fixture-status" role="status">{denied?'点集已拒绝':'点集授权有效'} · 可见点 {visible.join(',')}</span></header><div id="surface"><AuxiliaryView directory={directory} revisionId="r" projectName="第三批视频巡视关联验证" points={denied?[]:base.points} readings={readings} alarms={denied?null:[alarm]} message={denied?'测试：当前点集读取权限已撤销':''} preview={preview} onVisiblePoints={ids=>setVisible(previous=>JSON.stringify(previous)===JSON.stringify(ids)?previous:ids)} openReference={{projectId:'p',revisionId:'r',equipmentId:'fire1'}}/></div></>;
}
createRoot(document.getElementById('root')).render(<App/>);
