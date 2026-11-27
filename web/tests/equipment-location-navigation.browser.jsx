// Real shared navigation, controller and placement page; all API traffic is isolated.
import React,{useEffect,useState} from 'react';
import {createRoot} from 'react-dom/client';
import {createPortal} from 'react-dom';
import '../app/AppShell.jsx';
import {WorkspaceNavigation} from '../app/WorkspaceNavigation.jsx';
import ScadaWorkspace from '../hosts/scada/ScadaWorkspace.jsx';
import {ForwardChannelTree} from '../features/data/ForwardChannelTree.jsx';
const withChannels=new URLSearchParams(location.search).has('channels');
const requestedBusiness=new URLSearchParams(location.search).get('business');
const business=['forward','auxiliary','central'].includes(requestedBusiness)?requestedBusiness:'auxiliary';
const modules=['configuration','acquisition','points','forwarding','equipment','monitoring','alarms','control','history','identity'];
const workspaces=['engineering','ops','diagnostics'].map(id=>({id,entryPath:'/'+id}));
const project={projectId:'placement-navigation',name:'隔离导航核验站',rowVersion:'1',status:'active',activeRevisionId:'published'};
const session={user:{userId:'isolated-admin',username:'admin'},csrfToken:'isolated-csrf'};
const context={business,modules,workspaces,requestGeneration:1};
const nativeFetch=window.fetch;
const requests=[];
window.fetch=async(url,options={})=>{
 const path=new URL(url,location.origin).pathname;
 if(!path.startsWith('/api/'))return nativeFetch(url,options);
 requests.push({path,method:options.method||'GET'});
 document.documentElement.setAttribute('data-isolated-navigation-requests',JSON.stringify(requests));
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
 const [mobileOpen,setMobileOpen]=useState(false);
 const [treeTarget,setTreeTarget]=useState(null),[selection,setSelection]=useState(null);
 useEffect(()=>{if(withChannels)setTreeTarget(document.getElementById('forward-runtime-navigation'));},[]);
 return <div className="pc-app-shell host-scada" data-host-kind="scada" data-business={business}>
  <header className="pc-brand-bar"><button className="pc-central-menu-toggle" aria-label="打开导航" aria-expanded={mobileOpen} aria-controls="workspace-navigation" onClick={()=>setMobileOpen(open=>!open)}>☰</button><strong>PowerComm · 隔离导航核验</strong></header>
  <div className="pc-workspace-layout">
   <WorkspaceNavigation id="workspace-navigation" business={business} modules={modules} path={path} onNavigate={setPath} centralCanOpenUsers mobileOpen={mobileOpen} onMobileNavigate={()=>setMobileOpen(false)} items={[{id:'ops',path:'/ops',label:'运行监控',group:'runtime'},{id:'centralDiagnostics',path:'/diagnostics',label:'日志与事件',group:'maintenance'},{id:'systemInfo',path:'/system-info',label:'系统信息',group:'maintenance'}]}><div id="scada-engineering-navigation-slot"/></WorkspaceNavigation>
   <main className="pc-workspace-content"><ScadaWorkspace session={session} context={context} path={path} workspace={path.slice(1)} visible onNavigate={(next,after)=>{setPath(next);after?.();}}/></main>
   {treeTarget&&createPortal(<ForwardChannelTree channels={[{channelKey:'sample-input',channelId:'sample-input',nodeId:'sample-node',name:'示例采集通道（隔离）'}]} configuration={{destinations:[{destinationId:'sample-output',nodeId:'sample-node',name:'示例转发通道（隔离）',protocol:'iec104Server',enabled:true,iec104Server:{listenAddress:'192.0.2.1',port:2404}}]}} selection={selection} onSelect={setSelection}/>,treeTarget)}
  </div>
 </div>;
}
createRoot(document.getElementById('root')).render(<App/>);
