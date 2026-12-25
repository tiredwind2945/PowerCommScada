import React from 'react';
import {createRoot} from 'react-dom/client';
import {CollectorRuntime} from '../../../features/screens/CollectorRuntime.jsx';
import {generateCollectorPack,sampleCollectorRows} from '../../../features/screens/collector-generator.mjs';
import {collectorElements,elementReferences} from '../../../features/screens/collector.mjs';
import '../../../features/screens/screens.css';
const rows=sampleCollectorRows().map((row,i)=>({...row,bindings:Object.fromEntries(['isolator','lv1','lv2','out1','out2','voltage','current','activePower','reactivePower'].map((role,j)=>[role,{nodeId:'sim-node',pointId:`sim-${i}-${j}`,property:j<5?'state':'value',unit:j===5?'kV':j===6?'A':j===7?'kW':j===8?'kvar':'',decimals:2,states:j<5?[{value:'0',meaning:'open',label:'分',color:'#16803c'},{value:'1',meaning:'closed',label:'合',color:'#c62828'}]:[]}]))}));
const scene=generateCollectorPack({projectId:'collector-sample',prefix:'sample',stationName:'隔离样板 · 模拟值',source:'sample',rows}).scenes[0];
let mode='normal',counter=0;
class SimulatedSocket extends EventTarget {
 constructor(url){super();this.key=new URL(url).searchParams.get('deviceKey')||'';this.sequence=0;this.timer=setInterval(()=>this.frame(),200);}
 frame(){const refs=elementReferences(collectorElements(scene,this.key));const ms=Date.now(),now={seconds:String(Math.floor(ms/1000)),nanos:(ms%1000)*1000000};const points=refs.map((ref,i)=>{const metric=Number(ref.pointId.split('-')[2]);return {...ref,availability:'current',state:{schemaVersion:1,projectId:scene.projectId,nodeId:ref.nodeId,instanceId:'demo',streamId:'demo',sessionEpoch:'1',configRevision:'isolated-demo',availability:'current',point:{pointId:ref.pointId,bindingId:ref.pointId,channelId:'demo',sourceGeneration:'1',value:metric<5?{kind:'singlePoint',value:i%7!==0}:{kind:'float64',value:metric===5?35.12:180+Math.sin(counter/5)*4},quality:{validity:mode==='bad'?'bad':'good',freshness:mode==='stale'?'stale':'fresh',test:false,substituted:false,raw:null},sourceTime:null,receivedTime:now}}};});counter++;this.dispatchEvent(new MessageEvent('message',{data:JSON.stringify({schemaVersion:1,messageType:this.sequence?'ScreenDelta':'ScreenSnapshot',sequence:String(++this.sequence),projectId:scene.projectId,screenId:scene.screenId,revisionId:'isolated-demo',rowVersion:'1',deviceKey:this.key,points})}));}
 close(){clearInterval(this.timer);this.dispatchEvent(new Event('close'));}
}
globalThis.WebSocket=SimulatedSocket;
const doc={scene,revisionId:'isolated-demo',rowVersion:'1'},page={screens:[{screenId:scene.screenId,name:scene.name}]};
createRoot(document.getElementById('root')).render(<><div style={{padding:10,background:'#14344b',color:'#fff'}}>隔离交互样板 · 32台 · 全部数值由浏览器模拟，未连接现场或服务端 <select aria-label="模拟质量" onChange={e=>mode=e.target.value}><option value="normal">正常</option><option value="bad">坏质量</option><option value="stale">离线陈旧</option></select></div><CollectorRuntime document={doc} page={page} visible onLoad={()=>{}} onReload={()=>location.reload()}/></>);
