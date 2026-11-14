import React,{useMemo,useState} from 'react';
import {createRoot} from 'react-dom/client';
import {AuditPanel} from '../../../features/identity/AuditPanel.jsx';
import {createIdentityClient} from '../../../features/identity/client.mjs';
import '../../../features/identity/identity.css';
import '../../../shared/ui/controls.css';
const receipt={auditId:'9007199254741999',stableId:'c'.repeat(64),projectId:'p',actorId:'maintenance',action:'audit.retention.record',moduleId:'audit.retention',subjectType:'audit',subjectId:'original-id',outcome:'success',occurredAt:'2026-11-15T00:00:00.000Z',context:{},payloadSha256:'d'.repeat(64),categories:['operation','system'],level:'info',details:{retiredSequence:'9007199254740993',retiredPayloadSha256:'a'.repeat(64),archiveSha256:'b'.repeat(64)}};
const original=()=>({schemaVersion:1,projectId:'p',auditScope:'project',receiptAuditId:receipt.auditId,archiveSetSha256:'e'.repeat(64),archiveSha256s:['b'.repeat(64)],original:{sequence:receipt.details.retiredSequence,payloadSha256:receipt.details.retiredPayloadSha256,event:{schemaVersion:1,recordType:'auditEvent',stableId:'original-id',projectId:'p',moduleId:'network',actorId:'system',action:'network.channel.window',subjectType:'channel',subjectId:'channel',outcome:'success',occurredAt:'2025-01-01T00:00:00.000Z',context:{},details:{currentDisplayName:'归档中文原文',sampledNanos:999999999,receivedBytes:'18446744073709551615'}}}});
window.auditFixture={mode:'success',delay:0,pending:0};
function App(){
 const [business,setBusiness]=useState('forward'),[visible,setVisible]=useState(true),[allowed,setAllowed]=useState(true);
 const context=useMemo(()=>({projectId:'p',visible,csrfToken:'test'}),[visible,business]);
 const client=useMemo(()=>createIdentityClient(context,async(url,options)=>{
  const query=new URL(url,location.origin).searchParams;
  if(url.startsWith('/api/v1/iam/audit-archive')){window.auditFixture.pending++;const mode=window.auditFixture.mode;await new Promise(resolve=>setTimeout(resolve,window.auditFixture.delay));window.auditFixture.pending--;
   if(mode==='denied')return {ok:false,status:403,json:async()=>({message:'权限已撤销'})};
   if(mode==='corrupt')return {ok:false,status:503,json:async()=>({message:'归档核验失败'})};
   const body=original();body.auditScope=query.get('auditScope');if(body.auditScope==='instance')body.original.event.projectId='';return {ok:true,status:200,json:async()=>body};
  }
  return {ok:true,status:200,json:async()=>({schemaVersion:1,projectId:'p',auditArchiveReadEnabled:true,audit:[{...receipt,projectId:query.get('auditScope')==='instance'?'':'p'}],throughAuditId:receipt.auditId,nextAfter:'',availableActions:['listAudit','listInstanceAudit']})};
 }),[context]);
 return <main className="pc-app-shell pc-iam-panel" style={{padding:16}}><div><select aria-label="业务" value={business} onChange={e=>setBusiness(e.target.value)}>{['forward','auxiliary','central'].map(value=><option key={value}>{value}</option>)}</select><button onClick={()=>setVisible(v=>!v)}>切换可见</button><button onClick={()=>setAllowed(false)}>撤销读取</button><button onClick={()=>{setAllowed(true);setVisible(true);}}>恢复读取</button></div><AuditPanel context={context} client={client} actions={allowed?['listAudit','listInstanceAudit']:[]} onUnauthorized={()=>setAllowed(false)}/></main>;
}
createRoot(document.getElementById('root')).render(<App/>);
