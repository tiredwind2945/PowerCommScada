import React,{useEffect,useState} from 'react';
import {createRoot} from 'react-dom/client';
import {AuxiliaryView} from '../features/auxiliary/AuxiliaryView.jsx';
import {createRule} from '../features/alarms/model.mjs';
import {validateDirectory} from '../features/equipment/model.mjs';
import {createElement,createScene,validateScene} from '../features/screens/model.mjs';
import {cadToScene,fitCadTransform} from '../features/screens/cad-background.mjs';

const query=new URLSearchParams(location.search),legacy=query.has('legacy');
const projectId='spatial-floors',nodeId='node';
const station=(stationId,name)=>({stationId,name,code:stationId,description:''});
const directory={schemaVersion:1,projectId,stations:[station('north','北站'),station('south','南站')],areas:[],equipment:[]};
const points=[],scenes=[],alarmPoints=[];
function area(stationId,areaId,parentAreaId,type,name,sortOrder=0){
  directory.areas.push({stationId,areaId,parentAreaId,type,name,sortOrder,code:'',description:''});
}

// Simulated published PDF outlines in source coordinates, with a south corridor
// and three rooms. The upper level has different room widths and door positions.
function outline(names,upper){
  const segments=[],polygons=[],texts=[],anchors=[];
  const edges=upper?[0,420,720,1000]:[0,300,680,1000],corridor=upper?145:105;
  const line=(layer,x,y,x2,y2)=>segments.push({layer:'pdf:'+layer,a:[x,y],b:[x2,y2]});
  function room(name,x,y,right,top){
    polygons.push({layer:'pdf:room-area',points:[[x,y],[right,y],[right,top],[x,top]]});
    texts.push({layer:'pdf:room',text:name,x:(x+right)/2,y:y+(top-y)*.65});
  }
  line('wall',0,0,0,560);
  line('wall',1000,0,1000,560);
  line('wall',0,0,460,0);
  line('door',460,0,540,0);
  line('wall',540,0,1000,0);
  room('走廊',0,0,1000,corridor);
  names.forEach((name,i)=>{
    const x=edges[i],right=edges[i+1],mid=(x+right)/2,door=mid+(upper?45:-45);
    if(i)line('wall',x,corridor,x,560);
    line('wall',x,560,mid-68,560);
    line('window',mid-68,560,mid+68,560);
    line('wall',mid+68,560,right,560);
    line('wall',x,corridor,door-26,corridor);
    line('door',door-26,corridor,door+26,corridor);
    line('wall',door+26,corridor,right,corridor);
    room(name,x,corridor,right,560);
    anchors.push([mid,corridor+(560-corridor)*.37]);
  });
  const counts=new Map([['pdf:source-v3',0]]);
  for(const {layer} of [...segments,...polygons,...texts])counts.set(layer,(counts.get(layer)||0)+1);
  return {anchors,plan:{schemaVersion:1,units:'relative',bounds:[0,0,1000,560],segments,polygons,texts,
    layers:Array.from(counts,([name,count])=>({name,count})),warnings:[]}};
}

function sensor(stationId,areaId,equipmentId,name,code){
  const slots=[['temperature','温度','℃'],['humidity','湿度','%']].map(([slotId,name,unit])=>
    ({slotId,name,unit,required:true,allowedPointTypes:['analog']}));
  const pointBindings=slots.map(slot=>{
    const pointId=equipmentId+'.'+slot.slotId;
    points.push({pointId,name:name+' · '+slot.name,unit:slot.unit,sourceStatus:'active',canReadRealtime:true,
      sources:[{nodeId,channelId:'channel',bindingId:pointId,enabled:true}]});
    return {bindingId:equipmentId+'.slot.'+slot.slotId,slotId:slot.slotId,pointId};
  });
  directory.equipment.push({equipmentId,stationId,areaId,name,code,category:'aux.sensor.v2',description:'',
    configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots,pointBindings,
    cardTemplate:{schemaVersion:1,templateId:'sensor',version:2,roles:slots.map(({slotId})=>({roleId:slotId,slotId}))}});
}

function floor(stationId,building,buildingName,sourceFileId,digest,level,names,codePrefix,count){
  const screenId=building+'-'+level+'f',floorId='floor-'+screenId,name=level+'F · '+buildingName;
  if(!legacy&&level===1)area(stationId,building,'','building',buildingName);
  area(stationId,floorId,legacy?'':building,'floor',level+'F',level);
  const {plan,anchors}=outline(names,level===2),scene=createScene(projectId,screenId,name);
  const transform=fitCadTransform(plan.bounds,scene.width,scene.height);
  scene.cadBackground={schemaVersion:1,sourceFileId,sourceSha256:digest.repeat(64),sourceName:buildingName+'.pdf',
    stationId,areaId:legacy?'':floorId,unitsConfirmed:true,transform,plan};
  names.forEach((room,i)=>{
    const areaId=screenId+'-room-'+i;
    area(stationId,areaId,floorId,'room',room,i);
    if(i>=count)return;
    function place(number,offset){
      const equipmentId=screenId+'-s'+number,code=codePrefix+number;
      sensor(stationId,areaId,equipmentId,room+'温湿度 '+code,code);
      const [u,v]=anchors[i],{x,y}=cadToScene([u+offset,v],transform);
      scene.elements.push({...createElement('ellipse',x-11,y-11),id:'marker-'+equipmentId,width:22,height:22,
        equipmentId,placementStatus:i===2?'provisional':'manual',text:code});
      if(building==='main'&&i===0)alarmPoints.push(equipmentId+'.temperature');
    }
    place(i+1,0);
    // Two sensors share a room card, then need label collision avoidance when expanded.
    if(query.has('adjacent')&&screenId==='main-2f'&&i===1)place(3,11);
  });
  const errors=validateScene(scene);
  if(errors.length)throw Error(errors.join('。'));
  scenes.push(scene);
}

floor('north','main','主控楼','control-building','a',1,['主控室','继保室','通信室'],'M10',3);
floor('north','main','主控楼','control-building','a',2,['值班室','蓄电池室','设备间'],'M20',2);
floor('north','annex','附楼','annex-building','b',1,['附楼工具室','检修室','仓库'],'A10',1);
floor('south','south-main','主控楼','south-building','c',1,['南站主控室','会议室','休息室'],'S10',1);
const errors=validateDirectory(directory);
if(errors.length)throw Error(errors.join('。'));

// Only static assets reach Vite. Use target='list' for the catalog, or an
// individual screen ID to exercise a delayed or rejected detail read.
const nativeFetch=window.fetch.bind(window),calls=[];
const service={revisionId:'r',target:query.get('target')||'',delay:Number(query.get('delay')||0),
  denied:query.has('denied'),stale:query.has('stale')};
function wait(ms,signal){
  signal?.throwIfAborted();
  return new Promise((resolve,reject)=>{
    const timer=setTimeout(()=>{signal?.removeEventListener('abort',abort);resolve();},ms);
    function abort(){clearTimeout(timer);reject(signal.reason);}
    signal?.addEventListener('abort',abort,{once:true});
  });
}
window.fetch=async(input,options={})=>{
  const url=new URL(input instanceof Request?input.url:input,location.href),method=options.method||input.method||'GET';
  if(method!=='GET'||url.origin!==location.origin)return Response.json({message:'隔离夹具禁止写入或外部请求'},{status:403});
  if(!url.pathname.startsWith('/api/'))return nativeFetch(input,options);
  if(url.pathname!=='/api/v1/auxiliary/locations/published'||url.searchParams.get('projectId')!==projectId)
    return Response.json({message:'夹具未开放该接口'},{status:404});
  const screenId=url.searchParams.get('screenId'),signal=options.signal||input.signal;
  const {target,revisionId,delay}=service,affected=!target||target===(screenId||'list');
  const call={screenId,revisionId,status:'pending',delay:affected?delay:0};
  if(calls.length===200)calls.shift();
  calls.push(call);
  try{if(call.delay>0)await wait(call.delay,signal);signal?.throwIfAborted();}
  catch(error){call.status='aborted';throw error;}
  function respond(body,status=200){call.status=status;return Response.json(body,{status});}
  if(affected&&service.denied)return respond({message:'模拟楼层读取权限已撤销'},403);
  const head={schemaVersion:1,projectId,revisionId,revisionRowVersion:'1'};
  if(!screenId)return respond({...head,screens:scenes.map(({screenId,name})=>({screenId,name,rowVersion:'1'}))});
  const scene=scenes.find(item=>item.screenId===screenId);
  if(!scene)return respond({message:'未找到楼层'},404);
  return respond({...head,rowVersion:affected&&service.stale?'2':'1',scene});
};

function readingsFor({temperature,bad,tick}){
  const time={seconds:String(1795586400+tick),nanos:0};
  return Object.fromEntries(points.map(({pointId},i)=>{
    const value=pointId.endsWith('.humidity')?54+i:alarmPoints.includes(pointId)?temperature:21+i/10;
    return [JSON.stringify([nodeId,pointId]),{confirmed:true,state:{configRevision:service.revisionId,availability:'current',
      point:{pointId,value:{kind:'float64',value},sourceTime:time,receivedTime:time,
        quality:{validity:bad?'bad':'good',freshness:'fresh',test:false,substituted:false}}}}];
  }));
}
function alarmsFor({alarm,occurrence}){
  if(!alarm)return [];
  return alarmPoints.map(pointId=>({enabled:true,rule:{...createRule(projectId,service.revisionId),schemaVersion:3,
    ruleId:'high-'+pointId,nodeId,pointId,bindingId:pointId,channelId:'channel',kind:'analogHigh',
    threshold:30,severity:'major',guidance:''},state:{active:alarm===true,synchronized:true,indeterminate:false,
      acknowledged:false,occurrenceId:pointId+'-'+occurrence}}));
}

function App(){
  const [sample,setSample]=useState({bad:false,temperature:33.5,alarm:true,occurrence:1,tick:0});
  function update(patch){
    for(const key of Object.keys(service))if(Object.hasOwn(patch,key))service[key]=patch[key];
    setSample(previous=>{
      const next={...previous,...patch,tick:previous.tick+1};
      if(Object.hasOwn(patch,'alarm')){
        if(!Object.hasOwn(patch,'temperature'))next.temperature=next.alarm===true?33.5:23.5;
        if(next.alarm===true&&previous.alarm!==true)next.occurrence++;
      }
      return next;
    });
  }
  useEffect(()=>{
    window.fixture={update,calls};
    return ()=>{delete window.fixture;};
  },[]);
  return <>
    <header className="fixture">
      <strong>{legacy?'未关联建筑':'主控楼'} · PDF 楼层隔离数据</strong>
      <button id="toggle-quality" onClick={()=>update({bad:!sample.bad})}>切换品质</button>
      <button id="toggle-alarm" onClick={()=>update({alarm:!sample.alarm})}>切换告警</button>
      <button id="toggle-recovery" onClick={()=>update({alarm:sample.alarm===true?'recovered':true})}>触发或恢复</button>
      <button id="toggle-denied" onClick={()=>update({denied:!service.denied})}>切换权限</button>
      <button id="toggle-delay" onClick={()=>update({delay:service.delay?0:1000})}>切换延时</button>
      <button id="reload" onClick={()=>update({revisionId:'r'+(sample.tick+1)})}>切换修订</button>
      <output id="fixture-status">第 {sample.tick} 次更新 · {sample.temperature}℃ · {sample.bad?'坏品质':'好品质'} · {service.denied?'拒绝读取':'允许读取'} · {service.delay} ms</output>
    </header>
    <div id="surface"><AuxiliaryView controlContext={{visible:true}} directory={directory} revisionId={service.revisionId}
      projectName="隔离楼层测试站" points={points} readings={readingsFor(sample)} alarms={alarmsFor(sample)}
      embeddedShell onRefresh={()=>update({})}/></div>
  </>;
}
createRoot(document.getElementById('root')).render(<App/>);
