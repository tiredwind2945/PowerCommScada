import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import AppShell from '../app/AppShell.jsx';
import {ProjectSetup} from '../workspaces/engineering/ProjectSetup.jsx';
const params=new URLSearchParams(location.search),storeKey='station-fixture:'+ (params.get('case')||'default');
const initial={loggedIn:false,project:{projectId:'station-fixture',name:'默认工程',rowVersion:'1',status:'pending_activation',activeRevisionId:null},info:null,calls:[],receipts:{}};
const state=JSON.parse(sessionStorage.getItem(storeKey)||'null')||initial;
const persist=()=>sessionStorage.setItem(storeKey,JSON.stringify(state));
const json=(value,status=200)=>new Response(JSON.stringify(value),{status,headers:{'Content-Type':'application/json'}});
const session={schemaVersion:'1',user:{userId:'station-test-admin',username:'admin',displayName:'admin'},authzVersion:'1',csrfToken:'isolated-station-csrf'};
const workspaces=[{id:'engineering',name:'工程配置',entryPath:'/engineering'},{id:'ops',name:'运行监控',entryPath:'/ops'}];
const modules=['acquisition','points','configuration','monitoring','identity'];
const nativeFetch=window.fetch;
window.fetch=async(url,options={})=>{
  const path=new URL(url,location.origin).pathname,method=options.method||'GET';
  if(!path.startsWith('/api/'))return nativeFetch(url,options);
  const body=options.body?JSON.parse(options.body):null;
  if(path==='/api/v1/web/host')return json({schemaVersion:'1',webContractVersion:'1',hostKind:'scada',authKind:'sessionCookie'});
  if(path==='/api/v1/web/business')return json({schemaVersion:'1',state:'fixed',business:'auxiliary',writable:false});
  if(path==='/api/v1/auth/login'){if(body.username!=='admin'||body.password!=='admin123')return json({message:'登录失败'},401);state.loggedIn=true;persist();return json(session);}
  if(path==='/api/v1/auth/logout'){state.loggedIn=false;persist();return json({});}
  if(!state.loggedIn)return json({},401);
  if(path==='/api/v1/auth/me')return json(session);
  if(path==='/api/v1/web/context')return json({schemaVersion:'1',hostKind:'scada',configAuthority:'scadaProject',authzVersion:'1',modules,workspaces});
  if(path==='/api/v1/projects')return json({schemaVersion:'1',projects:[state.project],nextAfterProjectId:null});
  if(path==='/api/v1/draft-revisions/list')return json({schemaVersion:'1',projectId:state.project.projectId,projectRowVersion:state.project.rowVersion,activeRevisionId:null,drafts:state.info?[{revisionId:state.info.revisionId,status:'draft',basedOnRevisionId:null}]:[],nextBeforeRevisionNumber:null});
  if(path==='/api/v1/engineering/operation'){const receipt=state.receipts[new URL(url,location.origin).searchParams.get('operationId')];return json(receipt||{},receipt?200:404);}
  if(path==='/api/v1/engineering/setup'&&method==='GET')return state.readFail?json({message:'隔离读回失败'},422):json(state.info);
  if(['/api/v1/engineering/initialize','/api/v1/engineering/setup'].includes(path)&&method==='POST'){
    state.calls.push({path,operationId:body.operationId});persist();
    if(params.has('reject')&&!state.recovered)return json({message:'隔离模拟：保存失败'},422);
    const version=String(Number(state.info?.setupRowVersion||0)+1);
    state.project={...state.project,name:body.stationInfo?.name||body.setup?.stationInfo?.name||state.project.name,rowVersion:String(Number(state.project.rowVersion)+1)};
    state.info={schemaVersion:'1',projectId:state.project.projectId,projectName:state.project.name,projectRowVersion:state.project.rowVersion,revisionId:body.revisionId,revisionRowVersion:version,setupRowVersion:version,nodeIds:['node-fixture'],channelCount:0,pointCount:0,screenCount:0,generationInputCurrent:false,setup:body.setup||{schemaVersion:1,projectId:state.project.projectId,scheme:'auxiliary',sources:[],drawings:[],resolutions:{},generatedTemplateVersion:null,stationInfo:body.stationInfo}};
    const receipt={schemaVersion:'1',projectId:state.project.projectId,revisionId:body.revisionId,operationId:body.operationId,action:path.endsWith('initialize')?'initialize':'save',setupRowVersion:version,revisionRowVersion:version};state.receipts[body.operationId]=receipt;persist();
    return json(receipt);
  }
  return json({message:'隔离夹具未开放该接口'},404);
};
function Workspace({session,context}) {
  const [tick,setTick]=useState(0);
  return <ProjectSetup context={{...context,project:state.project,revisionId:state.info?.revisionId||'',actorUserId:session.user.userId,csrfToken:session.csrfToken,epoch:1,visible:true,editable:true,locked:false,pointContext:{editable:true},onCommitted:()=>setTick(tick+1)}}/>;
}
const virtualLocation={pathname:'/login',reload:()=>location.reload()};
const browser={document,location:virtualLocation,history:{replaceState:(_s,_t,path)=>{virtualLocation.pathname=path;},pushState:(_s,_t,path)=>{virtualLocation.pathname=path;}},addEventListener:window.addEventListener.bind(window),removeEventListener:window.removeEventListener.bind(window),setInterval:window.setInterval.bind(window),clearInterval:window.clearInterval.bind(window),setTimeout:window.setTimeout.bind(window),clearTimeout:window.clearTimeout.bind(window)};
const registry={hostKind:'scada',webContractVersion:'1',authKind:'sessionCookie',Workspace,modules,documentRoutes:['/','/login','/workspaces','/password','/ops','/engineering'],workspacePaths:['/ops','/engineering']};
createRoot(document.getElementById('root')).render(<AppShell registry={registry} browser={browser}/>);
