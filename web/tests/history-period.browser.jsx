// Shared acquisition page with isolated HTTP; never writes to the running service.
import React from 'react';
import {createRoot} from 'react-dom/client';
import '../app/AppShell.jsx';
import '../workspaces/engineering/engineering.css';
import {ProjectSetup} from '../workspaces/engineering/ProjectSetup.jsx';
import {newSource} from '../features/project/setup-client.mjs';
const params=new URLSearchParams(location.search),storageKey='history-period-fixture:'+(params.get('case')||'default');
const project={projectId:'period-fixture',name:'隔离保存期限测试站',rowVersion:'1',status:'active',activeRevisionId:'published-fixture'};
const csv='sourcePointId,name,type,ioa,typeId\np1,Temperature,analog,100,13\n';
const hash=Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',new TextEncoder().encode(csv))),b=>b.toString(16).padStart(2,'0')).join('');
const source={...newSource(),channelId:'channel-period',name:'隔离采集通道',nodeId:'node-period',remoteAddress:'192.0.2.1',port:2404,commonAddress:1,stationName:project.name,files:[{fileId:'file-period',name:'points.csv',format:'csv',contentBase64:btoa(csv),sha256:hash,sheetName:'',headerRow:1,mapping:{},defaults:{}}]};
const initial={schemaVersion:'1',projectId:project.projectId,projectName:project.name,projectRowVersion:'1',revisionId:'draft-period',revisionRowVersion:'1',setupRowVersion:'1',nodeIds:['node-period'],channelCount:1,pointCount:1,screenCount:0,generationInputCurrent:false,setup:{schemaVersion:1,projectId:project.projectId,scheme:params.get('business')||'auxiliary',sources:[source],drawings:[],resolutions:{},stationInfo:{name:project.name,voltageLevel:'110',city:'杭州市'},generatedTemplateVersion:null}};
let info=JSON.parse(sessionStorage.getItem(storageKey)||'null')||initial;
const requests=[],receipts=new Map(),nativeFetch=window.fetch;
function show(){document.querySelector('output').textContent=JSON.stringify({days:info.setup.historyRetentionDays??1095,requests});}
const json=(value,status=200)=>new Response(JSON.stringify(value),{status,headers:{'Content-Type':'application/json'}});
window.fetch=async(url,options={})=>{
 const path=new URL(url,location.origin).pathname,method=options.method||'GET';
 if(!path.startsWith('/api/'))return nativeFetch(url,options);
 requests.push({path,method});show();
 if(path==='/api/v1/engineering/operation')return json(receipts.get(new URL(url,location.origin).searchParams.get('operationId'))||{},404);
 if(path==='/api/v1/engineering/setup'&&method==='GET')return json(info);
 if(path==='/api/v1/engineering/setup'&&method==='POST'){
  const body=JSON.parse(options.body);if(params.has('reject'))return json({message:'隔离保存失败'},422);
  const version=String(Number(info.setupRowVersion)+1);info={...info,setup:body.setup,setupRowVersion:version,revisionRowVersion:version};
  sessionStorage.setItem(storageKey,JSON.stringify(info));show();
  const receipt={schemaVersion:'1',projectId:project.projectId,revisionId:info.revisionId,operationId:body.operationId,action:'save',setupRowVersion:version,revisionRowVersion:version};receipts.set(body.operationId,receipt);return json(receipt);
 }
 if(path==='/api/v1/engineering/plan')return json({schemaVersion:'1',projectId:project.projectId,revisionId:info.revisionId,revisionRowVersion:info.revisionRowVersion,setupRowVersion:info.setupRowVersion,planDetail:'full',ready:false,issueCount:1,issues:[{code:'ISOLATED_STOP',message:'隔离测试仅验证配置保存，未生成或发布采集配置。'}],warnings:[],files:[],candidates:[],channels:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64)});
 return json({message:'隔离验证未提供该接口'},404);
};
function App(){return <div className="pc-app-shell host-scada" data-host-kind="scada" data-business={info.setup.scheme}><header className="pc-brand-bar">隔离验证 · 采集配置</header><output style={{display:'none'}}/><main className="pc-workspace-content"><ProjectSetup context={{business:info.setup.scheme,project,revisionId:info.revisionId,csrfToken:'isolated',actorUserId:'period-admin',epoch:1,visible:true,editable:!params.has('readonly'),locked:params.has('readonly'),pointContext:{editable:true},modules:['configuration','acquisition','points','history']}}/></main></div>}
createRoot(document.getElementById('root')).render(<App/>);
