// Real shared navigation and policy editors, with isolated read-only fixture APIs.
import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import '../app/AppShell.jsx';
import {WorkspaceNavigation} from '../app/WorkspaceNavigation.jsx';
import ScadaWorkspace from '../hosts/scada/ScadaWorkspace.jsx';
const modules=['configuration','acquisition','points','forwarding','equipment','monitoring','alarms','control','history','identity'];
const workspaces=['engineering','ops','diagnostics'].map(id=>({id,entryPath:'/'+id}));
const project={projectId:'placement-navigation',name:'隔离导航核验站',rowVersion:'1',status:'active',activeRevisionId:'published'};
const session={user:{userId:'isolated-admin',username:'admin'},csrfToken:'isolated-csrf'};
const business=new URLSearchParams(location.search).get('business')||'auxiliary';
const context={business,modules,workspaces,requestGeneration:1};
const requests=[];
const draft={schemaVersion:'1',projectId:project.projectId,revisionId:'policy-draft',basedOnRevisionId:'published',revisionNumber:'2',rowVersion:'1',status:'draft',changeNote:'隔离策略编辑版本',updatedAtUtc:'2026-11-26T00:00:00.000Z'};
const nativeFetch=window.fetch;
window.fetch=async(url,options={})=>{
 const path=new URL(url,location.origin).pathname;
 if(!path.startsWith('/api/'))return nativeFetch(url,options);
 requests.push({path,method:options.method||'GET'});const output=document.querySelector('output');if(output)output.textContent=JSON.stringify(requests);
 const json=(value,status=200)=>new Response(JSON.stringify(value),{status,headers:{'Content-Type':'application/json'}});
 if(options.method&&options.method!=='GET')return json({message:'隔离导航夹具禁止写入'},403);
 if(path==='/api/v1/projects')return json({schemaVersion:'1',projects:[project],nextAfterProjectId:null});
 if(path==='/api/v1/draft-revisions/list')return json({schemaVersion:'1',projectId:project.projectId,projectRowVersion:'1',activeRevisionId:'published',drafts:[draft],nextBeforeRevisionNumber:null});
 if(path==='/api/v1/forwarding/published')return json({message:'隔离工程未配置转发'},404);
 if(path==='/api/v1/draft-revisions')return json(draft);
 if(path==='/api/v1/draft-channels/list')return json({schemaVersion:'1',projectId:project.projectId,revisionId:draft.revisionId,revisionRowVersion:'1',channels:[],nextAfterChannelId:null});
 if(path==='/api/v1/draft-artifacts')return json({schemaVersion:'1',projectId:project.projectId,revisionId:draft.revisionId,nodeId:'node-1',revisionRowVersion:'1',artifactRowVersion:'0',artifactCurrent:false});
 if(path==='/api/v1/alarms/draft')return json({schemaVersion:1,projectId:project.projectId,revisionId:draft.revisionId,revisionRowVersion:'1',rules:[]});
 if(path==='/api/v1/control/targets')return json({schemaVersion:1,targetSet:{schemaVersion:1,projectId:project.projectId,revisionId:draft.revisionId,rowVersion:'1',revisionRowVersion:'1',targets:[],scenes:[]}});
 if(path==='/api/v1/engineering/published/page')return json({schemaVersion:'1',projectId:project.projectId,projectName:project.name,revisionId:'published',revisionRowVersion:'1',nodeActualStatus:'not_verified',channels:[],points:[],directory:null,pointCount:0,nextAfterPointId:null,filter:{channelId:'',equipmentId:'',text:''}});
 if(path==='/api/v1/engineering/setup')return json({schemaVersion:'1',projectId:project.projectId,projectName:project.name,projectRowVersion:'1',revisionId:new URL(url,location.origin).searchParams.get('revisionId'),revisionRowVersion:'1',setupRowVersion:'1',nodeIds:[],channelCount:0,pointCount:0,screenCount:0,generationInputCurrent:false,setup:{schemaVersion:1,projectId:project.projectId,scheme:business,sources:[],drawings:[],resolutions:{},generatedTemplateVersion:null}});
 if(path==='/api/v1/iam/users')return json({schemaVersion:'1',projectId:project.projectId,users:[],nextAfterUserId:null});
 if(path==='/api/v1/publication-tasks')return json({code:'PUBLICATION_TASK_NOT_FOUND'},404);
 return json({message:'隔离导航夹具未配置工程内容'},403);
};
function App(){
 const [path,setPath]=useState('/diagnostics');
 return <div className="pc-app-shell host-scada" data-host-kind="scada" data-business={business}>
  <output hidden/><header className="pc-brand-bar"><strong>辅控系统 · 隔离导航核验</strong></header>
  <div className="pc-workspace-layout">
   <WorkspaceNavigation id="workspace-navigation" business={business} modules={modules} path={path} onNavigate={setPath} centralCanOpenUsers items={[{id:'ops',path:'/ops',label:'运行监控',group:'runtime'},{id:'centralDiagnostics',path:'/diagnostics',label:'日志与事件',group:'maintenance'}]}><div id="scada-engineering-navigation-slot"/></WorkspaceNavigation>
   <main className="pc-workspace-content"><ScadaWorkspace session={session} context={context} path={path} workspace={path.slice(1)} visible onNavigate={(next,after)=>{setPath(next);after?.();}}/></main>
  </div>
 </div>;
}
createRoot(document.getElementById('root')).render(<App/>);
