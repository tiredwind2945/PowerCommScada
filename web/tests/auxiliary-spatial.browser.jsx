import React,{useEffect,useState} from 'react';
import {createRoot} from 'react-dom/client';
import {AuxiliaryView} from '../features/auxiliary/AuxiliaryView.jsx';
import {createRule} from '../features/alarms/model.mjs';
import {cardTemplateDefinition} from '../features/equipment/card-template-model.mjs';
import {spatialBinding} from '../features/equipment/auxiliary-spatial.mjs';
import {validateDirectory} from '../features/equipment/model.mjs';
import {sha256} from '@noble/hashes/sha256';
import {bytesToHex} from '@noble/hashes/utils';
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
const query=new URLSearchParams(location.search),files=new Map(),downloads=[];
let site;
// Take complete assemblies from the bundled pump room so that all views have
// exactly the same coordinate system. Compact the binary views as well as the
// node hierarchy to give distant levels genuinely smaller transfers.
function portion(source,assemblies){
  const header=new DataView(source),size=header.getUint32(12,true);
  const original=JSON.parse(new TextDecoder().decode(new Uint8Array(source,20,size)));
  const doc={...original,scenes:[{}],nodes:[],meshes:[],accessors:[],bufferViews:[]};
  const runs=[];
  let cursor=0;
  function accessor(index){
    const data=original.accessors[index],view=original.bufferViews[data.bufferView];
    const bufferView=doc.bufferViews.push({...view,byteOffset:cursor})-1;
    runs.push({offset:cursor,data:new Uint8Array(source,28+size+(view.byteOffset||0),view.byteLength)});
    cursor=(cursor+view.byteLength+3)&~3;
    return doc.accessors.push({...data,bufferView})-1;
  }
  function node(index){
    const copy={...original.nodes[index]};
    if(copy.children)copy.children=copy.children.map(node);
    if(copy.mesh!==undefined){
      const mesh=structuredClone(original.meshes[copy.mesh]);
      for(const primitive of mesh.primitives){
        for(const key of Object.keys(primitive.attributes))primitive.attributes[key]=accessor(primitive.attributes[key]);
        if(primitive.indices!==undefined)primitive.indices=accessor(primitive.indices);
      }
      copy.mesh=doc.meshes.push(mesh)-1;
    }
    return doc.nodes.push(copy)-1;
  }
  doc.scenes[0].nodes=original.scenes[0].nodes.filter(id=>assemblies.includes(original.nodes[id].name)).map(node);
  doc.buffers=[{byteLength:cursor}];
  const json=new TextEncoder().encode(JSON.stringify(doc)),jsonSize=(json.length+3)&~3;
  const result=new Uint8Array(28+jsonSize+cursor),out=new DataView(result.buffer);
  result.set(new Uint8Array(source,0,20));
  out.setUint32(8,result.byteLength,true);out.setUint32(12,jsonSize,true);
  result.fill(32,20,20+jsonSize);result.set(json,20);
  out.setUint32(20+jsonSize,cursor,true);out.setUint32(24+jsonSize,0x004e4942,true);
  for(const run of runs)result.set(run.data,28+jsonSize+run.offset);
  return result.buffer;
}
async function siteManifest(){
  const bytes=await (await nativeFetch(new URL('../features/auxiliary/spatial/water/Scene.glb',import.meta.url))).arrayBuffer();
  function asset(label,data){
    const hash=bytesToHex(sha256(new Uint8Array(data)));
    files.set(hash,{label,data});
    return {sha256:hash,bytes:data.byteLength};
  }
  const model={schemaVersion:1,stationId,name:'泵房示例',...asset('main.detail',bytes),
    calibration:{origin:[-2.54,.02,2.05],axis:[2.61,.04,2.04],east:122.5,north:268,height:4.2,distance:8,bearing:90},
    anchors:[{equipmentId:'pump',point:[1.47,.65,1.37]},{equipmentId:'level',point:[-1.48,1.3,-.7]}]};
  if(query.has('lod')){
    const pump=['pump_gallery','drain_pump_assembly'],tank=['sump_tank','level_transmitter_assembly'];
    model.far=asset('main.far',portion(bytes,['room_plinth','room_enclosure',...pump,...tank]));
    model.zones=[
      {id:'pumps',name:'泵组区',...asset('pumps.detail',portion(bytes,[...pump,'water_headers','motor_valve_assembly','network_pressure_assembly'])),
        far:asset('pumps.far',portion(bytes,pump))},
      {id:'tank',name:'集水坑',...asset('tank.detail',portion(bytes,tank)),
        far:asset('tank.far',portion(bytes,['sump_tank']))}
    ];
  }
  return model;
}
window.fetch=async(input,options={})=>{
  const url=new URL(input instanceof Request?input.url:input,location.href);
  const method=options.method||input.method||'GET';
  if(method!=='GET'||url.origin!==location.origin)return Response.json({message:'隔离测试禁止写入或外部请求'}, {status:403});
  if(!url.pathname.startsWith('/api/'))return nativeFetch(input,options);
  if(url.pathname==='/api/v1/auxiliary/site-models/published'){
    if(!['projectId','revisionId','stationId'].every(k=>url.searchParams.get(k)===({projectId,revisionId,stationId})[k]))
      return Response.json({message:'站点不匹配'},{status:403});
    if(query.has('denySite'))return Response.json({message:'站点读取权限已撤销'},{status:403});
    const model=query.has('site')||query.has('lod')?await (site??=siteManifest()):null;
    if(url.searchParams.get('view')!=='manifest'){
      const file=files.get(url.searchParams.get('sha256'));
      if(!file||url.searchParams.get('setupRowVersion')!=='1')return Response.json({message:'本站文件或版本无效'},{status:409});
      downloads.push(file.label);
      if(query.get('failAsset')===file.label)return Response.json({message:'模拟文件不可用'},{status:503});
      if(query.has('denyAsset'))return Response.json({message:'无权读取站点模型'},{status:403});
      options.signal?.throwIfAborted();
      return new Response(file.data,{headers:{'Content-Type':'model/gltf-binary','Content-Length':String(file.data.byteLength)}});
    }
    return Response.json({schemaVersion:'1',projectId,revisionId,stationId,revisionRowVersion:'1',setupRowVersion:'1',model});
  }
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
    window.fixture={update,downloads};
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
