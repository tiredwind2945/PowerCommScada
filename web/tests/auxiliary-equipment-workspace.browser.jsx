import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import '../app/AppShell.jsx';
import {WorkspaceNavigation} from '../app/WorkspaceNavigation.jsx';
import ScadaWorkspace from '../hosts/scada/ScadaWorkspace.jsx';
import {AuxiliaryEquipmentWorkspace} from '../workspaces/engineering/AuxiliaryEquipmentWorkspace.jsx';
import {configureCardType} from '../features/auxiliary/device-cards/definitions.mjs';
import {createDirectory,createStation,createArea,createEquipment,validateDirectory} from '../features/equipment/model.mjs';
import {makeCadScene,placeAuxiliaryEquipment} from '../features/screens/engineering/cad-engineering.mjs';
import {parseCadDxf} from '../features/screens/cad-layout.mjs';
import {validateScene} from '../features/screens/model.mjs';
const pdfFixture=new URLSearchParams(location.search).has('pdf'),pdfEmpty=new URLSearchParams(location.search).get('pdf')==='empty';
let setupVersion='2',pdfLookups=0,generatedVersions={},pdfWrites=0,pdfPlans=0,pdfOriginals=0,generatedScenes=[],setup={schemaVersion:1,projectId:'review',scheme:'auxiliary',sources:[{channelId:'collector-1',name:'公共采集装置',files:[]}],drawings:[],resolutions:{}};
let revision='10',directoryVersion='2',sceneVersion='3',scene2Version='4',equipmentWrites=0,locationWrites=0,mode='',pending=false;
const directory=createDirectory('review');directory.stations=[{...createStation(),stationId:'station',name:'育仁变电站'}];directory.areas=[{...createArea('station'),areaId:'room',name:'控制室'}];
for(let i=0;i<12;i++){let d={...createEquipment('station','room'),equipmentId:'equipment-'+i,name:['控制室空调','继保室温湿度','消防泵房排水泵','通信室烟感','控制室灯光'][i%5]+(Math.floor(i/5)+1)+'号',code:'EQ-'+String(i+1).padStart(2,'0')};d=configureCardType(d,['air','sensor','pump','smoke','light'][i%5]);if(i<10){d.pointBindings=d.slots.map((s,n)=>({bindingId:'binding-'+i+'-'+n,slotId:s.slotId,pointId:'point-'+String(i).padStart(2,'0')+'-'+n}));d.configurationStatus='ready';}directory.equipment.push(d);}
const points=directory.equipment.flatMap((d,i)=>d.slots.map((s,n)=>({pointId:'point-'+String(i).padStart(2,'0')+'-'+n,name:d.name+' / '+s.name,type:s.allowedPointTypes[0],unit:s.unit,rowVersion:'1',iec104Inputs:[{bindingId:'input-'+i+'-'+n,channelId:'collector-1',ioa:100+i*10+n,typeId:s.allowedPointTypes[0]==='single_point'?1:13,enabled:true}],historyPolicy:null})));
const matchingFixture=new URLSearchParams(location.search).has('matching');let enableRequests=0,activeRevision='published',publicationTask=null;
if(matchingFixture){for(const d of directory.equipment.slice(0,5)){d.category='environment';d.slots=d.slots.map(s=>({...s,name:d.name+' / '+s.name}));}directory.equipment[4].slots[0].unit='invalid';}

const dxf=['0','SECTION','2','HEADER','9','$INSUNITS','70','6','0','ENDSEC','0','SECTION','2','ENTITIES',...[[0,0,30,0],[30,0,30,18],[30,18,0,18],[0,18,0,0],[10,0,10,18],[20,0,20,18],[0,9,30,9]].flatMap(([x,y,x2,y2])=>['0','LINE','8','WALL','10',String(x),'20',String(y),'11',String(x2),'21',String(y2)]),'0','TEXT','8','LABEL','10','4','20','13','40','1','1','控制室','0','ENDSEC','0','EOF',''].join('\n');
let scene=makeCadScene({projectId:'review',file:{fileId:'floor',name:'一层.dxf',sha256:'a'.repeat(64)},plan:parseCadDxf(dxf),stationId:'station',unitsConfirmed:true});scene.name='一层平面图';
for(let i=0;i<8;i++)scene=placeAuxiliaryEquipment(scene,directory.equipment[i],{x:120+i%3*280,y:140+Math.floor(i/3)*180});
let scene2=makeCadScene({projectId:'review',file:{fileId:'floor-2',name:'二层.dxf',sha256:'b'.repeat(64)},plan:parseCadDxf(dxf),stationId:'station',unitsConfirmed:true});scene2.name='二层平面图';scene2=placeAuxiliaryEquipment(scene2,directory.equipment[8],{x:220,y:220});
const receipts=new Map(),nativeFetch=globalThis.fetch;
const stats=()=>{const el=document.getElementById('fixture-stats');if(el)el.textContent=`隔离样本 · 设备写入 ${equipmentWrites} · 位置写入 ${locationWrites} · PDF原件 ${pdfOriginals} · PDF预览 ${pdfPlans} · PDF生成 ${pdfWrites} · 启用请求 ${enableRequests} · 离开保护 ${pending?'已启用':'空闲'}`;};
globalThis.fetch=async(input,options={})=>{
 const u=new URL(String(input),location.href);if(!u.pathname.startsWith('/api/'))return nativeFetch(input,options);
 const reply=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}}),common={schemaVersion:1,projectId:'review',revisionId:u.pathname.endsWith('/published')?activeRevision:'draft',revisionRowVersion:revision};
 if(matchingFixture){
  const b=options.body?JSON.parse(options.body):null,publishedCommon={schemaVersion:'1',projectId:'review',revisionId:'draft',nodeId:'node-1'};
  if(u.pathname==='/api/v1/draft-channels/list')return reply({...publishedCommon,revisionRowVersion:revision,nextAfterChannelId:null,channels:[{channelId:'collector-1',nodeId:'node-1',protocolId:'iec104',enabled:true}]});
  if(u.pathname==='/api/v1/draft-artifacts')return options.method==='POST'?reply({...publishedCommon,sourceRowVersion:b.expectedRevisionRowVersion,artifactRowVersion:'2'},201):reply({...publishedCommon,revisionRowVersion:revision,artifactRowVersion:'0',artifactCurrent:false});
  if(u.pathname==='/api/v1/publication-sources')return reply({...publishedCommon,sourceRowVersion:revision,artifactRowVersion:'2',expectedActualRevision:activeRevision,activationRequired:false});
  if(u.pathname==='/api/v1/publication-tasks'&&options.method==='POST'){publicationTask={...b,status:'pending_authorization',updatedAt:'2026-11-27T03:00:00.000Z'};return reply(publicationTask,201);}
  if(u.pathname==='/api/v1/publication-tasks/dispatch'){if(!publicationTask||publicationTask.status!=='pending_authorization')return reply({message:'不得重复下发'},409);enableRequests++;publicationTask.status='completed';activeRevision='draft';stats();return reply({schemaVersion:'1',projectId:'review',accepted:true,publicationId:b.publicationId},202);}
  if(u.pathname==='/api/v1/publication-tasks'&&publicationTask)return reply(publicationTask);
 }
 if(u.pathname==='/api/v1/publication-tasks')return reply({code:'PUBLICATION_TASK_NOT_FOUND'},404);
 if(u.pathname==='/api/v1/projects')return reply({schemaVersion:'1',projects:[{projectId:'review',name:'育仁变电站',status:'active',rowVersion:'1',activeRevisionId:activeRevision}],nextAfterProjectId:null});
 if(u.pathname==='/api/v1/draft-revisions/list')return reply({schemaVersion:'1',projectId:'review',projectRowVersion:'1',activeRevisionId:'published',drafts:[{schemaVersion:'1',projectId:'review',revisionId:'draft',basedOnRevisionId:'published',revisionNumber:'2',rowVersion:revision,status:'draft',changeNote:'独立组件评审',updatedAtUtc:'2026-11-27T00:00:00.000Z'}],nextBeforeRevisionNumber:null});
 if(u.pathname==='/api/v1/draft-revisions')return reply({schemaVersion:'1',projectId:'review',revisionId:'draft',basedOnRevisionId:'published',revisionNumber:'2',rowVersion:revision,status:'draft',changeNote:'独立组件评审',updatedAtUtc:'2026-11-27T00:00:00.000Z'});
 if(u.pathname==='/api/v1/iam/users')return reply({schemaVersion:'1',projectId:'review',users:[],nextAfterUserId:null});
 if(u.pathname==='/api/v1/equipment/operations'){const r=receipts.get(u.searchParams.get('operationId'));return r?reply(r):reply({message:'未找到原操作'},404);}
 if(['/api/v1/equipment/draft','/api/v1/equipment/published'].includes(u.pathname)){
  if(options.method==='PUT'){
   const b=JSON.parse(options.body);if(b.expectedDirectoryRowVersion!==directoryVersion||b.expectedRevisionRowVersion!==revision)return reply({message:'设备版本冲突'},409);
   const errors=validateDirectory(b.directory);if(errors.length)return reply({message:errors.join(' ')},400);
   Object.assign(directory,structuredClone(b.directory));revision=String(BigInt(revision)+1n);directoryVersion=String(BigInt(directoryVersion)+1n);equipmentWrites++;
   const r={...common,operationId:b.operationId,directoryRowVersion:directoryVersion,revisionRowVersion:revision,contentSha256:'a'.repeat(64),replayed:false};receipts.set(b.operationId,r);stats();if(mode==='equipment-unknown'){mode='';return reply({message:'隔离：回执丢失'},503);}return reply(r);
  }
  if(mode==='denied'){mode='';return reply({message:'隔离：设备读取权限已撤销'},403);}
  return reply({...common,rowVersion:directoryVersion,directory:structuredClone(directory)});
 }
 if(u.pathname==='/api/v1/engineering/pdf-upload'){const b=JSON.parse(options.body),nextOffset=b.offset+atob(b.contentBase64).length;return reply({schemaVersion:'1',projectId:'review',uploadId:b.uploadId,fileId:b.fileId,sha256:b.sha256,nextOffset,complete:nextOffset===b.totalBytes});}
 if(u.pathname==='/api/v1/engineering/operation'){if(mode==='pdf-recover'){if(pdfLookups++<8)return reply({message:'隔离：操作查询暂时不可达'},503);mode='';}const receipt=receipts.get(u.searchParams.get('operationId'));return receipt?reply(receipt):reply({message:'未找到原操作'},404);}
 if(u.pathname==='/api/v1/engineering/setup'){
  if(options.method==='POST'){const b=JSON.parse(options.body);if(b.expectedRevisionRowVersion!==revision||b.expectedSetupRowVersion!==setupVersion)return reply({message:'隔离：资料版本冲突'},409);setup=structuredClone(b.setup);revision=String(BigInt(revision)+1n);setupVersion=String(BigInt(setupVersion)+1n);pdfOriginals++;const receipt={schemaVersion:'1',projectId:'review',revisionId:'draft',operationId:b.operationId,action:'save',revisionRowVersion:revision,setupRowVersion:setupVersion};receipts.set(b.operationId,receipt);stats();return reply(receipt);}
  return reply({schemaVersion:'1',projectId:'review',revisionId:u.searchParams.get('revisionId'),revisionRowVersion:revision,setupRowVersion:setupVersion,nodeIds:['node-1'],setup});
 }
 if(['/api/v1/engineering/plan','/api/v1/engineering/generate'].includes(u.pathname)){
  const b=JSON.parse(options.body);if(b.expectedRevisionRowVersion!==revision||b.expectedSetupRowVersion!==setupVersion)return reply({message:'隔离：工程版本冲突'},409);
  const file=setup.drawings[0];if(!file)return reply({message:'请先选择 PDF'},400);
  const wanted=b.locationPages?.map(p=>p.page)||[1,2],existing=pdfEmpty?[]:[...scene.elements,...scene2.elements],located=new Set(existing.map(e=>e.equipmentId));
  const pages=wanted.map(n=>{let preview=structuredClone(n===1?scene:scene2);preview.screenId='pdf-floor-'+n;preview.name=n===1?'一层平面图':'二层平面图';preview.elements=[];preview.resources=[];Object.assign(preview.cadBackground,{sourceFileId:file.fileId,sourceName:file.name,sourceSha256:file.sha256});preview.cadBackground.plan.layers.push({name:'pdf:source-v3',count:0});const d=directory.equipment[n===1?9:10];preview=placeAuxiliaryEquipment(preview,d,{x:n===1?360:620,y:240});preview.elements[0].placementStatus='provisional';return {fileId:file.fileId,page:n,screenId:preview.screenId,name:preview.name,preview};});
  const equipment=directory.equipment.map(d=>{const p=pages.find(p=>p.preview.elements.some(e=>e.equipmentId===d.equipmentId));return {equipmentId:d.equipmentId,name:d.name,pointCount:d.pointBindings.length,status:located.has(d.equipmentId)?'preserved':p?'matched':'unmatched',...(p?{screenId:p.screenId,label:d.code}:{})};});
  const locationAnalysis={stationId:'station',pages,equipment,matched:equipment.filter(d=>d.status==='matched').length,preserved:equipment.filter(d=>d.status==='preserved').length,pending:equipment.filter(d=>d.status==='unmatched').length};
  if(u.pathname.endsWith('/plan')){pdfPlans++;stats();return reply({schemaVersion:'1',projectId:'review',revisionId:'draft',revisionRowVersion:revision,setupRowVersion:setupVersion,generationKind:'auxiliary_locations',ready:true,issues:[],files:[],candidates:[],channels:[],warnings:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64),planCreatedAtUtc:'2026-11-27T02:00:00.000Z',locationAnalysis});}
  generatedScenes=pages.map(p=>p.preview);generatedVersions=Object.fromEntries(generatedScenes.map(s=>[s.screenId,'1']));revision=String(BigInt(revision)+1n);setupVersion=String(BigInt(setupVersion)+1n);pdfWrites++;const receipt={schemaVersion:'1',projectId:'review',revisionId:'draft',operationId:b.operationId,action:'generate',revisionRowVersion:revision,setupRowVersion:setupVersion};receipts.set(b.operationId,receipt);stats();if(mode==='pdf-unknown'){mode='pdf-recover';pdfLookups=0;return reply({message:'隔离：生成回执暂时不可达'},503);}return reply(receipt);
 }
 if(u.pathname==='/api/v1/draft-points/list'){
  const text=u.searchParams.get('text')||'',after=u.searchParams.get('afterPointId')||'',limit=Number(u.searchParams.get('limit')||50),all=points.filter(p=>p.pointId>after&&(!text||p.pointId.includes(text)||p.name.includes(text))),page=all.slice(0,limit);
  return reply({...common,schemaVersion:'1',points:page,nextAfterPointId:all.length>limit?page.at(-1).pointId:null});
 }
 if(u.pathname==='/api/v1/engineering/published/page'){
  const equipmentId=u.searchParams.get('equipmentId')||'',after=u.searchParams.get('afterPointId')||'',limit=Number(u.searchParams.get('limit')||50),device=directory.equipment.find(d=>d.equipmentId===equipmentId),all=points.filter(p=>p.pointId>after&&device?.pointBindings.some(b=>b.pointId===p.pointId)),page=all.slice(0,limit);
  return reply({schemaVersion:'1',projectId:'review',projectName:'育仁变电站',revisionId:'published',revisionRowVersion:revision,nodeActualStatus:'not_verified',directory:structuredClone(directory),channels:[{channelId:'collector-1',nodeId:'node-1',role:'acquisition',protocolId:'iec104',enabled:true,rowVersion:'1',iec104Client:{schemaVersion:1,configType:'iec104Client',remoteAddress:'192.0.2.10',port:2404,localAddress:'',commonAddress:1,stationTimeZone:'UTC',autoReconnect:true,reconnectIntervalMs:5000,automaticGeneralInterrogation:true}}],points:page,pointCount:points.length,nextAfterPointId:all.length>limit?page.at(-1).pointId:null,filter:{channelId:'',equipmentId,text:''}});
 }
 if(u.pathname.startsWith('/api/v1/auxiliary/locations/')){
  if(mode==='location-denied'&&options.method!=='PUT'){mode='';return reply({message:'隔离：位置读取失败'},403);}
  if(options.method==='PUT'){
   const b=JSON.parse(options.body);if(pdfFixture&&generatedScenes.some(s=>s.screenId===b.scene.screenId)){if(b.expectedRevisionRowVersion!==revision||b.expectedScreenRowVersion!==generatedVersions[b.scene.screenId])return reply({message:'隔离：版本冲突'},409);const errors=validateScene(b.scene);if(errors.length)return reply({message:errors.join(' ')},400);generatedScenes=generatedScenes.map(s=>s.screenId===b.scene.screenId?structuredClone(b.scene):s);generatedVersions[b.scene.screenId]=String(BigInt(generatedVersions[b.scene.screenId])+1n);revision=String(BigInt(revision)+1n);locationWrites++;stats();return reply({...common,revisionRowVersion:revision,rowVersion:generatedVersions[b.scene.screenId],scene:b.scene});}if(mode==='location-conflict'){mode='';return reply({message:'隔离：位置版本冲突'},409);}
   const second=b.scene.screenId===scene2.screenId;if(b.expectedRevisionRowVersion!==revision||b.expectedScreenRowVersion!==(second?scene2Version:sceneVersion))return reply({message:'位置版本冲突'},409);
   const errors=validateScene(b.scene);if(errors.length)return reply({message:errors.join(' ')},400);if(second){scene2=structuredClone(b.scene);scene2Version=String(BigInt(scene2Version)+1n);}else{scene=structuredClone(b.scene);sceneVersion=String(BigInt(sceneVersion)+1n);}revision=String(BigInt(revision)+1n);locationWrites++;stats();return reply({...common,revisionRowVersion:revision,rowVersion:second?scene2Version:sceneVersion,scene:second?scene2:scene});
  }
  if(pdfFixture){const all=[...(pdfEmpty?[]:[scene,scene2]),...generatedScenes],target=all.find(s=>s.screenId===u.searchParams.get('screenId'));return reply(u.searchParams.has('screenId')?{...common,rowVersion:generatedVersions[target?.screenId]||(target?.screenId===scene2.screenId?scene2Version:sceneVersion),scene:structuredClone(target)}:{...common,screens:all.map(s=>({screenId:s.screenId,name:s.name,rowVersion:generatedVersions[s.screenId]||(s.screenId===scene2.screenId?scene2Version:sceneVersion)}))});}
  const second=u.searchParams.get('screenId')===scene2.screenId;return reply(u.searchParams.has('screenId')?{...common,rowVersion:second?scene2Version:sceneVersion,scene:structuredClone(second?scene2:scene)}:{...common,screens:[{screenId:scene.screenId,name:scene.name,rowVersion:sceneVersion},{screenId:scene2.screenId,name:scene2.name,rowVersion:scene2Version}]});
 }
 return reply({message:'隔离夹具未装配该接口'},404);
};
function Fixture(){const [readOnly,setReadOnly]=useState(false),[epoch,setEpoch]=useState(1),[reference,setReference]=useState(null);return <div className="pc-app-shell" data-business="auxiliary" style={{padding:'0 24px',minHeight:'100vh'}}><div style={{height:60,display:'flex',alignItems:'center',justifyContent:'space-between',borderBottom:'1px solid #24618f'}}><strong>PowerComm · 辅控系统</strong><small id="fixture-stats"/></div><div style={{display:'flex',gap:10,padding:'8px 0',fontSize:11}}><button onClick={()=>{setReadOnly(v=>!v);setEpoch(v=>v+1);}}>切换只读</button>{pdfFixture&&<button onClick={()=>mode='pdf-unknown'}>下次PDF生成回执未知</button>}<button onClick={()=>mode='equipment-unknown'}>下次设备回执未知</button><button onClick={()=>mode='location-conflict'}>下次位置冲突</button><button onClick={()=>{mode='denied';setEpoch(v=>v+1);}}>读取撤权</button><button onClick={()=>setEpoch(v=>v+1)}>重新挂载</button><button onClick={()=>{mode='location-denied';setEpoch(v=>v+1);}}>位置读取失败</button><button onClick={()=>setReference({equipmentId:'equipment-8',screenId:scene2.screenId,nonce:Date.now()})}>打开二层设备引用</button></div><AuxiliaryEquipmentWorkspace key={epoch} context={{business:'auxiliary',canPublish:!readOnly,onPublish:matchingFixture?()=>{if(pending)throw Error('未保存时不得启用');enableRequests++;stats();}:undefined,projectId:'review',revisionId:readOnly?'published':'draft',actorUserId:'isolated-review',csrfToken:'isolated',visible:true,editable:!readOnly,readOnly,epoch,openReference:reference,initialTab:reference||pdfFixture?'location':'config',canStartEditing:true,onStartEditing:()=>{setReadOnly(false);setEpoch(v=>v+1);},onPendingChange:value=>{pending=value;stats();}}}/></div>;}
const modules=['configuration','acquisition','points','forwarding','equipment','monitoring','alarms','control','history','identity'];
function ShellFixture(){const [path,setPath]=useState('/engineering');return <div className="pc-app-shell host-scada" data-host-kind="scada" data-business="auxiliary"><header className="pc-brand-bar"><strong>PowerComm · 辅控系统 · 隔离示例</strong></header><div className="pc-workspace-layout"><WorkspaceNavigation id="workspace-navigation" business="auxiliary" modules={modules} path={path} onNavigate={setPath} centralCanOpenUsers items={[{id:'ops',path:'/ops',label:'运行监控',group:'runtime'},{id:'centralDiagnostics',path:'/diagnostics',label:'日志与事件',group:'maintenance'}]}><div id="scada-engineering-navigation-slot"/></WorkspaceNavigation><main className="pc-workspace-content"><ScadaWorkspace session={{user:{userId:'isolated-shell',username:'admin'},csrfToken:'isolated'}} context={{business:'auxiliary',modules,workspaces:['engineering','ops','diagnostics'].map(id=>({id,entryPath:'/'+id})),requestGeneration:1}} path={path} workspace={path.slice(1)} visible onNavigate={(next,after)=>{setPath(next);after?.();}}/></main></div></div>;}
const fixtureRoot=createRoot(document.getElementById('root'));
fixtureRoot.render(new URLSearchParams(location.search).has('shell')?<ShellFixture/>:<Fixture/>);

if(import.meta.hot)import.meta.hot.dispose(()=>fixtureRoot.unmount());
