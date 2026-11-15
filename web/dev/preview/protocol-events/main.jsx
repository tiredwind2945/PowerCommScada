import React,{useMemo,useState} from 'react';import {createRoot} from 'react-dom/client';
import {AuditPanel} from '../../../features/identity/AuditPanel.jsx';import {createIdentityClient} from '../../../features/identity/client.mjs';
import '../../../features/identity/identity.css';import '../../../shared/ui/controls.css';
const source='11111111-2222-3333-4444-555555555555';
const rows=['connecting','initializing','disconnected','connecting','running'].map((phase,i)=>({auditId:String(900+i),stableId:`event-${i}`,projectId:'p',actorId:'forward-runtime',moduleId:'integration.forward.protocol',action:phase==='disconnected'?'protocol.event.problem':'protocol.event.observed',subjectType:'channel',subjectId:'channel-1',outcome:'success',occurredAt:`2026-11-15T01:00:0${i}.123Z`,context:{sourceId:source,configRevision:'rev-1',requestId:'',reasonCode:phase==='disconnected'?'protocol_failure':'none'},details:{phase,sourceEventSequence:String(9007199254740991n+BigInt(i)),sampledNanos:999999999,protocol:'iec104',protocolEventKind:'channel',completionEvidence:'state_observed'},categories:['network'],level:phase==='disconnected'?'warning':'info'}));
window.protocolFixture={queries:[],delay:0,denied:false};
function App(){const [business,setBusiness]=useState('forward'),[visible,setVisible]=useState(true),[allowed,setAllowed]=useState(true);
 const context=useMemo(()=>({projectId:'p',visible}),[business,visible]);const client=useMemo(()=>createIdentityClient(context,async(url)=>{
  const query=Object.fromEntries(new URL(url,location.origin).searchParams);window.protocolFixture.queries.push(query);const denied=window.protocolFixture.denied;const delay=window.protocolFixture.delay;await new Promise(r=>setTimeout(r,delay));
  if(denied)return {ok:false,status:403,json:async()=>({message:'读取权限已撤销'})};
  let selected=query.sourceId?[...rows].reverse():[rows[2]];if(query.sourceId&&query.sourceId!==source)selected=[];
  return {ok:true,status:200,json:async()=>({schemaVersion:1,projectId:'p',audit:selected,throughAuditId:'999',nextAfter:'',availableActions:['listAudit']})};
 }),[context]);
 return <div className="pc-app-shell"><main className="pc-iam-panel" style={{padding:16}}><select aria-label="业务" value={business} onChange={e=>setBusiness(e.target.value)}>{['forward','auxiliary','central'].map(x=><option key={x}>{x}</option>)}</select><button onClick={()=>setVisible(x=>!x)}>切换可见</button><button onClick={()=>{setAllowed(true);window.protocolFixture.denied=false;}}>恢复读取</button><AuditPanel context={context} client={client} actions={allowed?['listAudit']:[]} onUnauthorized={()=>setAllowed(false)}/></main></div>;
}createRoot(document.getElementById('root')).render(<App/>);
