// Controller integration fixture. No live service/device mutation.
import {mountScadaController} from '../../../web/hosts/scada/controller.js';
import html from '../../../web/hosts/scada/workspace.html';
import '../../../web/workspaces/engineering/engineering.css';
import '../../../web/workspaces/engineering/scada.css';
const mode=new URLSearchParams(location.search).get('case')||'success';
const resumeCentral=mode.includes('-resume');
const container=document.querySelector('#fixture');container.innerHTML=html;
let setup,publishedView,holdNextProjectRead=false,dispatched=0,prepared=0,queries=0,cancelled=0,navigation='',mappingReviewRequested=null,projectReads=0,raceStarted=false;
const project={projectId:'fixture',name:'隔离发布流程验证',status:'pending_activation',rowVersion:'1',activeRevisionId:null};
const draft={revisionId:'draft-fixture',basedOnRevisionId:null,rowVersion:'1'};
if(mode==='restored-completed'||resumeCentral){project.status='active';project.activeRevisionId=mode==='central-resume-stale'?'other-revision':draft.revisionId;}
const task={projectId:'fixture',revisionId:mode==='restored-other'?'draft-original':draft.revisionId,publicationId:'publish-fixture',nodeId:'node-fixture',status:mode==='restored-completed'||resumeCentral?'completed':'pending_authorization'};
const channel={channelId:'input-fixture',nodeId:task.nodeId,protocolId:'iec104',enabled:true,iec104Client:{remoteAddress:'127.0.0.1',port:2404}};
const output=document.querySelector('#fixture-result'),runtimeSelection={current:null};
function report(){output.textContent=JSON.stringify({mode,prepared,dispatched,queries,cancelled,navigation,mappingReviewRequested,phase:setup?.publicationPhase,loading:setup?.loading,locked:setup?.locked});}
const nativeFetch=window.fetch.bind(window);
window.fetch=async(url,options)=>{
 if(!String(url).startsWith('/api/v1/projects'))return nativeFetch(url,options);
 projectReads++;
 const body=JSON.stringify({schemaVersion:'1',projects:[project],nextAfterProjectId:null});
 if(holdNextProjectRead){holdNextProjectRead=false;await new Promise(resolve=>setTimeout(resolve,200));}
 return new Response(body,{status:200});
};
const workflow={
  listDrafts:async()=>({activeRevisionId:project.activeRevisionId,projectRowVersion:project.rowVersion,drafts:project.activeRevisionId?[]:[draft],nextBeforeRevisionNumber:null}),
  readDraft:async revisionId=>({...draft,revisionId}),
  restoreTask:async()=>mode==='cancel'||mode.startsWith('restored-')||resumeCentral?task:null,
  targets:async()=>({nodes:[task.nodeId],channels:[channel],revisionRowVersion:'1'}),
  artifactVersions:async()=>({artifactFormat:'legacy'}),
  prepare:async options=>{prepared++;mappingReviewRequested=options?.reviewForwarding;report();if(mode==='invalid')throw Error('采集地址检查未通过');return {task,channels:[channel],activationRequired:true,revisionRowVersion:'1',artifactRowVersion:'1'};},
  reviewExisting:async(id,options)=>workflow.prepare(options),
  dispatch:async()=>{dispatched++;report();if(mode==='unknown')throw Error('连接中断，下发结果待核验');if(mode==='central-race'){holdNextProjectRead=true;publishedView.onRefreshProject();}project.activeRevisionId=task.revisionId;project.status='active';project.rowVersion='2';},
  cancel:async()=>{cancelled++;report();return {...task,status:'expired'};},
  query:async()=>{queries++;report();return {...task,status:mode==='unknown'||mode==='cancel'?'pending_authorization':'completed'};},
};
const views={reset(){},dispose(){},createEngineeringWorkflow:()=>workflow,
 updatePublishedConfiguration(context){publishedView=context;},
 updateProjectSetup(context){setup=context;report();const root=document.querySelector('#engineering-setup-root');root.innerHTML='';const button=document.createElement('button');button.textContent='发布';button.disabled=!context.revisionId||context.loading||context.locked;button.onclick=()=>mode==='restored-other'?context.onPublicationRecovery():context.onGenerateAndRun(context.revisionId);root.append(button);if(mode==='auxiliary-race'&&!raceStarted&&projectReads>=2&&context.publicationPhase==='completed'&&!context.loading){raceStarted=true;holdNextProjectRead=true;publishedView.onRefreshProject();}if(context.publicationRecovery?.canCancel){const cancel=document.createElement('button');cancel.textContent='取消未发布任务';cancel.onclick=()=>context.onCancelPublication();root.append(cancel);}},
};
mountScadaController({container,views,workspace:'engineering',visible:true,session:{user:{userId:'fixture-user-'+mode},csrfToken:'fixture-csrf'},context:{runtimeSelection,business:mode.startsWith('central-')?'central':mode.startsWith('auxiliary-')?'auxiliary':'forward',modules:['configuration','monitoring'],workspaces:[{id:'engineering',entryPath:'/engineering'},{id:'ops',entryPath:'/ops'}]},onNavigate:(path,complete)=>{if(mode==='auxiliary-guard'){let allow=document.querySelector('#fixture-allow-navigation');if(!allow){allow=document.createElement('button');allow.id='fixture-allow-navigation';allow.textContent='允许进入实时数据';allow.onclick=()=>{navigation=path;complete?.();report();};output.after(allow);}return false;}navigation=path;complete?.();report();return true;},onSessionExpired:()=>{throw Error('Unexpected session expiry');}});
report();
