import React, {useState} from 'react';
import {createRoot} from 'react-dom/client';
import {ProjectSetup} from '../workspaces/engineering/ProjectSetup.jsx';
import {emptySetup} from '../features/project/setup-client.mjs';
import '../workspaces/engineering/engineering.css';
import '../hosts/scada/scada.css';
import '../app/management-theme.css';
import '../app/central-theme.css';

let operation='',operationRevision='',writes=0,unknown=false,lookupAvailable=false,version=1;
const auxiliary=new URLSearchParams(location.search).get('business')==='auxiliary';
const business=auxiliary?'auxiliary':'forward';
const setup=emptySetup('target',business);
globalThis.fetch=async (input,options={})=>{
  const url=new URL(input,location.href);const path=url.pathname;
  if(path==='/api/v1/engineering/setup')return Response.json({schemaVersion:'1',projectId:'target',revisionId:url.searchParams.get('revisionId'),revisionRowVersion:String(version),setupRowVersion:String(version),nodeIds:['target-a','target-b'],projectName:'采集转发工程',channelCount:0,pointCount:0,setup});
  if(path==='/api/v1/engineering/initialize'){const body=JSON.parse(options.body);version=1;return Response.json({schemaVersion:'1',projectId:'target',revisionId:body.revisionId,operationId:body.operationId,action:'initialize',setupRowVersion:'1',revisionRowVersion:'1'});}
  if(path.endsWith('/preview')){const body=JSON.parse(options.body);return Response.json({schemaVersion:'1',projectId:'target',revisionId:body.revisionId,sourceProject:'来源工程',backupTimeUtc:'2026-11-16T00:00:00.000Z',channelCount:2,pointCount:50000,screenCount:2,alarmCount:3,controlCount:1,destinations:[{id:'destination-1',name:'接收端'}],sourceNodes:['source-node'],targetNodes:['target-a','target-b'],zipSha256:'a'.repeat(64),projectRowVersion:'1',revisionRowVersion:String(version),setupRowVersion:String(version)});}
  if(path.endsWith('/import')){const body=JSON.parse(options.body);writes++;operation=body.operationId;operationRevision=auxiliary?body.operationId:body.revisionId;version++;if(unknown)throw Error('fixture lost response');return Response.json({schemaVersion:'1',projectId:'target',revisionId:operationRevision,operationId:operation,action:auxiliary?'initialize':'forwardImport',setupRowVersion:String(version),revisionRowVersion:String(version),requestSha256:'b'.repeat(64)});}
  if(path.endsWith('/operation')){if(unknown&&!lookupAvailable)return Response.json({message:'暂不可查询'},{status:503});return Response.json({schemaVersion:'1',projectId:'target',revisionId:operationRevision,operationId:operation,action:auxiliary?'initialize':'forwardImport',setupRowVersion:String(version),revisionRowVersion:String(version),requestSha256:'b'.repeat(64)});}
  if(path.endsWith('/'+(auxiliary?'auxiliary-backup':'forward-backup')))return new Response('PK fixture',{headers:{'Content-Type':'application/zip'}});
  return new Response('',{status:404});
};
function Fixture(){
  const [revision,setRevision]=useState('draft'),[pending,setPending]=useState(false),[result,setResult]=useState(''),[instance,setInstance]=useState(0),[published,setPublished]=useState('');
  return <div className="pc-app-shell" data-business={business}><div className="backup-fixture-controls">
    <button onClick={()=>{unknown=true;lookupAvailable=false;}}>模拟提交结果未知</button><button onClick={()=>{lookupAvailable=true;}}>恢复原操作查询</button>
    <button onClick={()=>{const transfer=new DataTransfer();transfer.items.add(new File(['test'],'sample.zip',{type:'application/zip'}));const input=document.querySelector('dialog input[type=file]');if(input){input.files=transfer.files;input.dispatchEvent(new Event('change',{bubbles:true}));}}}>选择生成的测试包</button>
    <button onClick={()=>{version=1;setPublished('');setRevision('');setInstance(value=>value+1);}}>使用空白工程</button><button onClick={()=>{setPublished('published');setRevision('');setInstance(value=>value+1);}}>使用已发布工程</button><span>待处理：{String(pending)} {result}</span></div>
    <div className="scada-workspace"><div className="workspace-panel"><div id="engineering-panel"><ProjectSetup key={instance} context={{business,visible:true,epoch:1,actorUserId:'tester',csrfToken:'fixture',revisionId:revision,project:{projectId:'target',name:'采集转发工程',status:published?'active':'pending_activation',activeRevisionId:published,rowVersion:'1'},drafts:[],onPendingChange:setPending,onCommitted:info=>{setRevision(info.revisionId);setResult(`回调，写入次数 ${writes}`);}}}/></div></div></div>
  </div>;
}
createRoot(document.getElementById('root')).render(<Fixture/>);
