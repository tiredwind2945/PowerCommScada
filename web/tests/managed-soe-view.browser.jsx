import React from 'react';
import {createRoot} from 'react-dom/client';
import {AuditPanel} from '../features/identity/AuditPanel.jsx';
import {eventInstant} from '../features/identity/managed-soe.mjs';
import {channelKeyFor} from '../features/data/model.mjs';

const stamp=Math.floor(Date.now()/1000)*1000;
const channel={nodeId:'node-a',channelId:'input',name:'进线采集',archived:false};
channel.channelKey=channelKeyFor(channel);
function row(n,kind,phase,delta) {
  const source=kind==='source';
  return {auditId:String(n),projectId:'p',moduleId:source?'integration.forward.protocol':'integration.forward',
    action:source?(phase==='running'?'protocol.event.observed':'protocol.event.problem'):'forward.connection.observed',
    subjectType:source?'channel':'node',subjectId:source?'input':'node-a',
    occurredAt:new Date(stamp+delta).toISOString(),
    context:{sourceId:'center-boot',configRevision:'r',requestId:`epoch:${n}`},
    details:{sourceBootId:'forward-boot',nodeId:'node-a',phase,protocolEventKind:'channel',protocol:'iec104'}};
}
const rows=[row(1,'source','disconnected',-45000),row(2,'center','disconnected',-35000),
  row(3,'source','running',-25000),row(4,'center','connected',-15000)];
const client={async list(section,filters={}){return {audit:rows.filter(x=>!filters.action||x.action===filters.action),nextAfter:null,throughAuditId:'4',availableActions:['listAudit']};}};
const reply=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}});
const point={pointId:'internal-point-id',name:'进线开关位置信号',unit:'',valueKind:'single_point',metadataRevisionId:'r',
  metadataUnavailable:false,sourceStatus:'active',canReadRealtime:true,canReadHistory:true,historySources:['events'],
  sources:[{nodeId:'node-a',channelId:'input',bindingId:'binding-1',enabled:true}]};
globalThis.fetch=async input=>{
  const url=new URL(String(input),location.href),p=url.searchParams;
  const catalog={schemaVersion:1,projectId:'p',purpose:'history',activeRevisionId:'r'};
  if(url.pathname==='/api/v1/runtime/catalog/channels')return reply({...catalog,channels:[channel],nextAfterChannelKey:null});
  if(url.pathname==='/api/v1/runtime/catalog/points')return reply({...catalog,points:p.get('q')?[point]:[],nextAfterPointId:null});
  if(url.pathname!=='/api/v1/history/events')return reply({message:'隔离 fixture 未提供此接口'},403);
  if(p.has('afterSequence'))return reply({code:'HISTORY_EVENT_CURSOR_EXPIRED',message:'SOE 保留起点已变化，请重新查询。'},409);
  const receivedTime=eventInstant(stamp-30000), centerIngestedAt=eventInstant(stamp-10000);
  const event={pointId:point.pointId,bindingId:'binding-1',channelId:'input',eventId:'event-1',eventKind:'pointTransition',
    sequence:'1',sourceGeneration:'1',effectiveConfigRevision:'r',origin:'live',sourceEventId:null,sourceSequence:null,
    value:{kind:'singlePoint',value:true},quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:null},
    receivedTime,sourceTime:null};
  return reply({schemaVersion:1,projectId:'p',pointId:p.get('pointId')||'',
    from:{seconds:p.get('fromSeconds'),nanos:Number(p.get('fromNanos'))},
    through:{seconds:p.get('throughSeconds'),nanos:Number(p.get('throughNanos'))},truncated:true,
    nextAfter:{...receivedTime,nodeId:'node-a',streamId:'stream-1',sequence:'1'},
    retainedFrom:p.has('pointId')?eventInstant(stamp-33000):null,samples:[{projectId:'p',nodeId:'node-a',streamId:'stream-1',event,centerIngestedAt,pointName:point.name,pointStateSemantics:{schemaVersion:1,origin:'manual',falseText:'分位',trueText:'合位',ruleVersion:'',category:''}}]});
};
const business=new URL(location.href).searchParams.get('business')==='central'?'central':'auxiliary';
createRoot(document.getElementById('root')).render(<main className="pc-app-shell" data-business={business}>
  <AuditPanel context={{projectId:'p',activeRevisionId:'r',visible:true,business,auditOnly:true}} client={client} actions={['listAudit']}/>
</main>);
