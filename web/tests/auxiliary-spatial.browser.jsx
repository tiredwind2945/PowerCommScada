import React,{useEffect,useState} from 'react';
import {createRoot} from 'react-dom/client';
import {AuxiliaryView} from '../features/auxiliary/AuxiliaryView.jsx';
import {createRule} from '../features/alarms/model.mjs';
import {cardTemplateDefinition} from '../features/equipment/card-template-model.mjs';
import {spatialBinding} from '../features/equipment/auxiliary-spatial.mjs';
import {validateDirectory} from '../features/equipment/model.mjs';
import catalog from '../../contracts/equipment/v1/auxiliary-spatial.json' with {type:'json'};

const projectId='spatial-fixture',stationId='station',revisionId='r',nodeId='node';
const all=new URLSearchParams(location.search).has('all');
if(all)document.title='辅控六场景 · 隔离测试';
const points=[];
function equipment(id,name,instanceId){
  const type=cardTemplateDefinition(id,2);
  const roles=type.roles.filter(role=>role.required||id==='light'&&role.id==='fault');
  const device={equipmentId:id,stationId,areaId:all?type.module:'room',name,category:type.category,code:id,description:'',
    configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],
    cardTemplate:{schemaVersion:1,templateId:id,version:type.version,roles:roles.map(role=>({
      roleId:role.id,slotId:role.id,...(role.type==='singlePoint'?{activeValue:true}:{})
    }))},
    slots:roles.map(role=>({slotId:role.id,name:role.name,unit:role.unit,required:role.required,
      allowedPointTypes:[role.type==='analog'?'analog':'single_point']})),
    pointBindings:roles.map(role=>{
      const pointId=id+'.'+role.id;
      points.push({pointId,name:name+' · '+role.name,unit:role.unit,metadataRevisionId:revisionId,
        sourceStatus:'active',canReadRealtime:true,sources:[{nodeId,channelId:'channel',bindingId:pointId,enabled:true}]});
      return {bindingId:id+'.slot.'+role.id,slotId:role.id,pointId};
    })};
  return {...device,auxiliarySpatial:spatialBinding(device,instanceId)};
}
const directory={schemaVersion:1,projectId,
  stations:[{stationId,name:'隔离测试站',code:'S',description:''}],
  areas:all?catalog.scenes.map(({module,label},sortOrder)=>({
    stationId,areaId:module,parentAreaId:'',type:'room',name:label,code:module,description:'',sortOrder
  })):[{stationId,areaId:'room',parentAreaId:'',type:'room',name:'给排水泵房',code:'P',description:'',sortOrder:0}],
  equipment:[equipment('pump','1号排水泵','drain_pump'),equipment('level','1号液位计','level_transmitter')]};
if(all)directory.equipment.push(
  equipment('sensor','1号温湿度传感器','temperature_humidity'),
  equipment('oil','1号主变油温','oil_temperature'),
  equipment('infrared','1号红外探测器','infrared_detector'),
  equipment('smoke','1号烟感','smoke_detector'),
  equipment('light','检修区照明回路','light_1')
);
const errors=validateDirectory(directory);
if(errors.length)throw Error(errors.join('。'));

// Only the real bundled 3D assets and other local static resources go to Vite.
const nativeFetch=window.fetch.bind(window);
window.fetch=async(input,options={})=>{
  const url=new URL(input instanceof Request?input.url:input,location.href);
  const method=options.method||input.method||'GET';
  if(method!=='GET'||url.origin!==location.origin)return Response.json({message:'隔离测试禁止写入或外部请求'}, {status:403});
  if(!url.pathname.startsWith('/api/'))return nativeFetch(input,options);
  if(url.pathname==='/api/v1/auxiliary/locations/published'){
    return Response.json({schemaVersion:1,projectId,revisionId,revisionRowVersion:'1',screens:[]});
  }
  return Response.json({message:'夹具未提供该业务接口'},{status:404});
};

const alarmRules=[
  ['high-water','level.level',2],
  ['high-temperature','sensor.temperature',30],
  ['high-oil','oil.temperature',80],
  ['intrusion','infrared.alarm'],
  ['smoke','smoke.alarm'],
  ['light-fault','light.fault'],
].slice(0,all?6:1).map(([ruleId,pointId,threshold])=>({
  ...createRule(projectId,revisionId),schemaVersion:3,nodeId,ruleId,pointId,bindingId:pointId,channelId:'channel',
  severity:'major',guidance:'',...(threshold===undefined?{}:{kind:'analogHigh',threshold})
}));
function alarmsFor({alarm,occurrence}){
  if(!alarm)return [];
  return alarmRules.map(rule=>({enabled:true,rule,state:{active:alarm!=='recovered',synchronized:true,
    indeterminate:false,acknowledged:false,occurrenceId:rule.ruleId+'-'+occurrence}}));
}
function readingsFor({running,level,bad,tick,alarm}){
  const active=alarm===true;
  const values={'pump.running':running,'pump.fault':false,'level.level':level,
    'sensor.temperature':active?33.5:23.5,'sensor.humidity':56,'oil.temperature':active?86:61,
    'infrared.alarm':active,'smoke.alarm':active,'light.state':true,'light.fault':active};
  const instant={seconds:String(1795586400+tick),nanos:0};
  return Object.fromEntries(points.map(({pointId})=>{
    const value=values[pointId];
    return [JSON.stringify([nodeId,pointId]),{confirmed:true,state:{configRevision:revisionId,availability:'current',
      point:{pointId,value:{kind:typeof value==='boolean'?'singlePoint':'float64',value},
        quality:{validity:bad?'bad':'good',freshness:'fresh',test:false,substituted:false},sourceTime:instant,receivedTime:instant}}}];
  }));
}

function App(){
  const [sample,setSample]=useState({running:true,level:2.35,bad:false,alarm:true,tick:0,occurrence:1});
  function update(patch){
    setSample(previous=>{
      const next={...previous,...patch,tick:previous.tick+1};
      if(all&&Object.hasOwn(patch,'alarm')){
        if(!Object.hasOwn(patch,'level'))next.level=next.alarm===true?2.35:1.25;
        if(next.alarm===true&&previous.alarm!==true)next.occurrence++;
      }
      return next;
    });
  }
  useEffect(()=>{
    window.fixture={update};
    return ()=>{delete window.fixture;};
  },[]);
  return <>
    <header className="fixture">
      <strong>{all?'三维六场景':'三维泵房'} · 隔离数据</strong>
      <button id="toggle-pump" onClick={()=>update({running:!sample.running})}>切换水泵</button>
      <button id="toggle-level" onClick={()=>update({level:sample.level===2.35?1.25:2.35})}>切换液位</button>
      <button id="toggle-quality" onClick={()=>update({bad:!sample.bad})}>切换品质</button>
      <button id="toggle-alarm" onClick={()=>update({alarm:!sample.alarm})}>切换告警</button>
      {all&&<button id="toggle-recovery" onClick={()=>update({alarm:sample.alarm===true?'recovered':true})}>
        {sample.alarm===true?'恢复未确认':'触发告警'}</button>}
      <output id="fixture-status">第 {sample.tick} 次更新 · 水泵{sample.running?'运行':'停止'} · {sample.level} m · 品质{sample.bad?'无效':'有效'} · {!sample.alarm?'无告警':sample.alarm==='recovered'?'6 条已恢复未确认':all?'6 条告警发生中':'液位高告警'}</output>
    </header>
    <div id="surface"><AuxiliaryView controlContext={{visible:true}} directory={directory} revisionId={revisionId} projectName="隔离测试站"
      points={points} readings={readingsFor(sample)} alarms={alarmsFor(sample)} embeddedShell onRefresh={()=>update({})}/></div>
  </>;
}
createRoot(document.getElementById('root')).render(<App/>);
