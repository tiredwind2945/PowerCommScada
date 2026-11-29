// In-memory API fixture: no request reaches a running engineering service.
import {createStation,createEquipment} from '../features/equipment/model.mjs';
import '../hosts/scada/scada.css';
import '../features/auxiliary/v2/live-surface.css';
import '../app/management-theme.css';
import '../app/central-unified.css';
import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {CadEngineeringPanel} from '../features/screens/engineering/CadEngineeringPanel.jsx';
import {AuxiliaryLocation} from '../features/auxiliary/AuxiliaryLocation.jsx';
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
import {AuxiliaryDrawingImport} from '../features/auxiliary/engineering/AuxiliaryDrawingImport.jsx';
import '../shared/ui/engineering-task.css';
import '../workspaces/engineering/project-setup.css';
const params=new URLSearchParams(location.search),real=params.get('real')==='1',source=params.get('source');
const scenes=source?.startsWith('/@fs/')?await (await fetch(source)).json():[{schemaVersion:1,projectId:'p',screenId:'floor',name:'首层',width:800,height:400,background:'#f8fafc',gridSize:10,elements:[],resources:[],cadBackground:{schemaVersion:1,sourceFileId:'pdf',sourceSha256:'a'.repeat(64),sourceName:'floor.pdf',stationId:'s',areaId:'',unitsConfirmed:true,transform:{scale:1,offsetX:20,offsetY:350},plan:{schemaVersion:1,units:'relative',bounds:[0,0,700,300],layers:[{name:'pdf:source-v3',count:0},{name:'pdf:wall',count:4}],segments:[{a:[0,0],b:[700,0],layer:'pdf:wall'},{a:[700,0],b:[700,300],layer:'pdf:wall'},{a:[700,300],b:[0,300],layer:'pdf:wall'},{a:[0,300],b:[0,0],layer:'pdf:wall'}],polygons:[],texts:[],warnings:[]}}}];
function App(){
 const [selected,setSelected]=useState(0),[original,setOriginal]=useState(false),[device,setDevice]=useState(null),[statusSample,setStatusSample]=useState('normal');
 const shownModels=React.useMemo(()=>params.has('status')?models.map(model=>({...model,sourceTime:'2026-11-26 16:20:00',card:{...model.card,type:{...model.card.type,id:'sensor',name:'温湿度传感器',roles:[{id:'temperature',name:'温度',type:'analog',unit:'℃',bound:true,current:statusSample!=='unknown'},{id:'humidity',name:'湿度',type:'analog',unit:'%',bound:true,current:statusSample!=='unknown'}]},sample:{unknown:statusSample==='unknown',tone:statusSample,status:({normal:'数据有效',warning:'温度越限',unknown:'数据未知'})[statusSample],values:{temperature:statusSample==='warning'?38.2:23.6,humidity:56}}}})):models,[statusSample]);
 const scene=scenes[selected],group=React.useMemo(()=>({scene,pointIds:[],entries:[{screenId:scene.screenId,name:scene.name,rowVersion:'1',equipmentIds:scene.elements.map(e=>e.equipmentId).filter(Boolean)}]}),[scene]);
 return <main style={{padding:20,fontFamily:'"Noto Sans CJK SC","Microsoft YaHei",sans-serif',color:'#173557',background:'#f1f5fa',minHeight:'100vh',boxSizing:'border-box'}}>
  <h1 style={{fontSize:18}}>育仁变 · 图纸设备定位核验</h1><p>真实 PDF 轮廓 / 隔离设备样本 · 非运行工程{params.has('status')?' · 状态与读数均为测试样本':''}</p>
  <nav style={{display:'flex',gap:10,flexWrap:'wrap'}}>{scenes.map((s,i)=><button key={s.screenId} onClick={()=>{setSelected(i);setOriginal(false);setDevice(null);}} aria-pressed={i===selected}>{s.name.match(/(?:-3\.200|4\.800|0\.000)m/)?.[0]||s.name}{s.name.includes('SF6')?' · SF6':''}</button>)}<button onClick={()=>setOriginal(!original)}>{original?'查看生成平面图':'原图对照'}</button></nav>
  {params.has('status')&&<div aria-label="隔离状态样本">{[['normal','模拟有效读数'],['warning','模拟温度告警'],['unknown','模拟数据未知']].map(([state,label])=><button key={state} onClick={()=>setStatusSample(state)}>{label}</button>)}</div>}
  <div className="aux-app aux-native" data-theme="light" style={{background:'#fff',border:'1px solid #d7e2f2',marginTop:16,padding:12,height:'calc(100vh - 230px)',minHeight:480,display:'flex',flexDirection:'column'}}>
   <h2 style={{fontSize:15}}>{scene.name}</h2>
   {original?<img style={{width:'100%',minHeight:0,objectFit:'contain'}} src={'data:image/jpeg;base64,'+scene.resources[0]?.dataBase64}/>:<AuxiliaryLocation projectId={projectId} revisionId="r" devices={devices} models={shownModels} context={{stationId,equipmentIds:devices.map(d=>d.equipmentId),selectedEquipmentId:device?.equipmentId}} overviewGroup={group} preview onSelectDevice={setDevice}/>}
   {device&&<aside role="status" aria-label="已选择设备" style={{padding:12,borderTop:'1px solid #d7e2f2'}}><strong>{device.name}</strong> · {device.code} · 草稿设备，无运行读数</aside>}
  </div>
 </main>;
}


const projectId=scenes[0].projectId,stationId=scenes[0].cadBackground.stationId;
const devices=scenes.flatMap(s=>s.elements).map(e=>({...createEquipment(stationId),equipmentId:e.equipmentId,name:({TT09:'温度传感器 TT09',HT09:'湿度传感器 HT09'})[e.text]||e.text,code:e.text}));
if(!devices.length)devices.push({...createEquipment(stationId),equipmentId:'device-1',name:'TT09',code:'TT09'});
devices.push({...createEquipment(stationId),equipmentId:'pending-device',name:'未匹配设备2',code:'TEST02'});
const directory={schemaVersion:1,projectId,stations:[{...createStation(),stationId,name:'育仁变',code:'YR'}],areas:[],equipment:devices};
const models=projectAuxiliarySnapshot({directory,revisionId:'r',preview:true}).devices;
let info={schemaVersion:'1',projectId,projectRowVersion:'1',revisionId:'r',projectName:'图纸隔离工程',revisionRowVersion:'1',setupRowVersion:'1',nodeIds:['n'],setup:{schemaVersion:1,projectId,scheme:'auxiliary',sources:[],drawings:[],resolutions:{}}},savedScenes=real||params.has('editor')?structuredClone(scenes):[],denied=false,lost=params.has('lost'),receipt;
const calls=[];const originalFetch=window.fetch;const json=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}});
const summary=()=>({schemaVersion:1,projectId,revisionId:'r',revisionRowVersion:info.revisionRowVersion});
window.fetch=async(url,options={})=>{
 const u=new URL(url,location.href);if(!u.pathname.startsWith('/api/'))return originalFetch(url,options);
 const method=options.method||'GET',body=options.body?JSON.parse(options.body):{};calls.push({path:u.pathname,method,stage:body.stage});
 if(denied)return json({message:'隔离撤权'},403);
 if(u.pathname==='/api/v1/engineering/pdf-upload')return json({schemaVersion:'1',projectId,...body,nextOffset:body.offset+atob(body.contentBase64).length,complete:body.offset+atob(body.contentBase64).length===body.totalBytes});
 if(u.pathname==='/api/v1/engineering/setup'&&method==='GET')return json(info);
 if(['/api/v1/engineering/setup','/api/v1/engineering/generate'].includes(u.pathname)&&method==='POST'){
  info={...info,setup:body.setup||info.setup,revisionRowVersion:String(+info.revisionRowVersion+1),setupRowVersion:String(+info.setupRowVersion+1)};
  if(body.stage==='locations'&&!savedScenes.length)savedScenes=structuredClone(scenes);
  receipt={schemaVersion:'1',projectId,revisionId:'r',operationId:body.operationId,action:body.stage?'generate':'save',revisionRowVersion:info.revisionRowVersion,setupRowVersion:info.setupRowVersion};
  if(body.stage&&lost)return json({message:'隔离模拟响应丢失'},503);return json(receipt);
 }
 if(u.pathname==='/api/v1/engineering/operation')return lost?json({message:'隔离回执暂不可读'},403):json(receipt);
 if(u.pathname==='/api/v1/engineering/plan')return json({...info,ready:true,issues:[],files:[],candidates:[],channels:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64),warnings:[],locationAnalysis:{stationId,pages:scenes.map(s=>({screenId:s.screenId,name:s.name})),equipment:devices.map((d,i)=>({equipmentId:d.equipmentId,name:d.name,pointCount:0,status:i===devices.length-1?'unmatched':'matched',label:d.code})),matched:devices.length-1,preserved:0,pending:1}});
 if(u.pathname==='/api/v1/equipment/draft')return json({...summary(),rowVersion:'1',directory});
 if(u.pathname==='/api/v1/auxiliary/locations/draft'){
  if(method==='PUT'){savedScenes=savedScenes.map(s=>s.screenId===body.scene.screenId?body.scene:s);info.revisionRowVersion=String(+info.revisionRowVersion+1);return json({...summary(),rowVersion:'2',scene:body.scene});}
  const id=u.searchParams.get('screenId');return json(id?{...summary(),rowVersion:'1',scene:savedScenes.find(s=>s.screenId===id)}:{...summary(),screens:savedScenes.map(s=>({screenId:s.screenId,name:s.name,rowVersion:'1'}))});
 }
 return json({message:'未开放的隔离能力'},403);
};
function Workflow(){const [pending,setPending]=useState(false),[closed,setClosed]=useState(false),[tick,setTick]=useState(0);return <main className="ps-workspace eg-equipment-placement" style={{padding:20}}><h1>图纸导入与定位 · 隔离验证</h1><div><button onClick={()=>{lost=false;setTick(tick+1);}}>恢复回执</button><button onClick={()=>{denied=true;setTick(tick+1);}}>撤销隔离权限</button><span data-testid="pending">{pending?'有待处理内容':'已完成'}</span></div>{closed?<p>已返回采集配置</p>:<AuxiliaryDrawingImport context={{projectId,revisionId:'r',actorUserId:'drawing-fixture',epoch:1,csrfToken:'fixture',business:'auxiliary'}} onPendingChange={setPending} onClose={()=>setClosed(true)} onSaved={()=>setTick(tick+1)}/>}<details><summary>隔离请求记录</summary><pre data-testid="calls">{JSON.stringify(calls)}</pre></details></main>}
createRoot(document.getElementById('root')).render(params.has('editor')?<main style={{padding:20}} className="eg-equipment-placement"><CadEngineeringPanel context={{projectId,revisionId:'r',csrfToken:'fixture',business:'auxiliary',placement:true,openReference:{screenId:scenes.find(s=>s.elements.some(e=>e.equipmentId))?.screenId}}}/></main>:real?<App/>:<Workflow/>);
