// Real shared navigation, controller and placement page; all API traffic is isolated.
import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import '../app/AppShell.jsx';
import {WorkspaceNavigation} from '../app/WorkspaceNavigation.jsx';
import ScadaWorkspace from '../hosts/scada/ScadaWorkspace.jsx';
const modules=['configuration','acquisition','points','forwarding','equipment','monitoring','alarms','control','history','identity'];
const workspaces=['engineering','ops','diagnostics'].map(id=>({id,entryPath:'/'+id}));
const project={projectId:'placement-navigation',name:'隔离导航核验站',rowVersion:'1',status:'active',activeRevisionId:'published'};
const session={user:{userId:'isolated-admin',username:'admin'},csrfToken:'isolated-csrf'};
const context={business:'auxiliary',modules,workspaces,requestGeneration:1};
const nativeFetch=window.fetch;
window.fetch=async(url,options={})=>{
 const path=new URL(url,location.origin).pathname;
 if(!path.startsWith('/api/'))return nativeFetch(url,options);
 const json=(value,status=200)=>new Response(JSON.stringify(value),{status,headers:{'Content-Type':'application/json'}});
 if(options.method&&options.method!=='GET')return json({message:'隔离导航夹具禁止写入'},403);
 if(path==='/api/v1/projects')return json({schemaVersion:'1',projects:[project],nextAfterProjectId:null});
 if(path==='/api/v1/draft-revisions/list')return json({schemaVersion:'1',projectId:project.projectId,projectRowVersion:'1',activeRevisionId:'published',drafts:[],nextBeforeRevisionNumber:null});
 if(path==='/api/v1/iam/users')return json({schemaVersion:'1',projectId:project.projectId,users:[],nextAfterUserId:null});
 if(path==='/api/v1/publication-tasks')return json({code:'PUBLICATION_TASK_NOT_FOUND'},404);
 return json({message:'隔离导航夹具未配置工程内容'},403);
};
function App(){
 const [path,setPath]=useState('/engineering');
 return <div className="pc-app-shell host-scada" data-host-kind="scada" data-business="auxiliary">
  <header className="pc-brand-bar"><strong>辅控系统 · 隔离导航核验</strong></header>
  <div className="pc-workspace-layout">
   <WorkspaceNavigation id="workspace-navigation" business="auxiliary" modules={modules} path={path} onNavigate={setPath} centralCanOpenUsers items={[{id:'ops',path:'/ops',label:'运行监控',group:'runtime'},{id:'centralDiagnostics',path:'/diagnostics',label:'日志与事件',group:'maintenance'}]}><div id="scada-engineering-navigation-slot"/></WorkspaceNavigation>
   <main className="pc-workspace-content"><ScadaWorkspace session={session} context={context} path={path} workspace={path.slice(1)} visible onNavigate={(next,after)=>{setPath(next);after?.();}}/></main>
  </div>
 </div>;
}
createRoot(document.getElementById('root')).render(<App/>);
