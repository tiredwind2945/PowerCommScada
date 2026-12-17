const number = /^(0|[1-9][0-9]{0,19})$/;
const id = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/;
export const SOE_DIAGNOSTIC_ACTIONS = [
  'forward.connection.observed', 'protocol.event.problem', 'protocol.event.observed', 'protocol.event.gap',
];
const time = value => typeof value === 'string' ? Date.parse(value) : NaN;
export function eventInstantMillis(value) {
  if (!value || typeof value.seconds!=='string' || !/^-?\d{1,13}$/.test(value.seconds)
      || !Number.isInteger(value.nanos) || value.nanos<0 || value.nanos>=1e9) return NaN;
  return Number(value.seconds)*1000+value.nanos/1e6;
}
export const eventInstant = ms => ({seconds:String(Math.floor(ms/1000)),nanos:(ms%1000+1000)%1000*1e6});
export const soeChannelKey = (node, channel) => node+'\x1f'+channel;
export function managedSoeIncidents(rows, projectId, channels) {
  const names = new Map(channels.map(c=>[soeChannelKey(c.nodeId,c.channelId),c.name===c.channelId?'':c.name]));
  const byNode = new Map();
  for (const c of channels) {
    if (!names.get(soeChannelKey(c.nodeId,c.channelId))) continue;
    const labels=byNode.get(c.nodeId)??new Set();
    labels.add(c.name);byNode.set(c.nodeId,labels);
  }
  const sorted=rows.filter(row=>row?.projectId===projectId && typeof row.auditId==='string'
    && number.test(row.auditId) && Number.isFinite(time(row.occurredAt)))
    .slice().sort((a,b)=>time(a.occurredAt)-time(b.occurredAt) || (BigInt(a.auditId)<BigInt(b.auditId)?-1:1));
  const pending=new Map(), latest=new Map(), gaps=new Map(), seen=new Set();
  for (const row of sorted) {
    if (seen.has(row.auditId)) continue;
    seen.add(row.auditId);
    const d=row.details??{},c=row.context??{},start=time(row.occurredAt), node=d.nodeId;
    if (!id.test(node??'')) continue;
    if (row.moduleId==='integration.forward.protocol' && row.action==='protocol.event.gap'
        && d.protocolEventKind==='gap' && d.phase==='admission_gap') {
      gaps.set(node,{id:row.auditId,kind:'journal',name:[...(byNode.get(node)??[])].slice(0,2).join('、')||'节点名称未核验',
        start, end:null,lost:typeof d.lostRecords==='string'&&number.test(d.lostRecords)?d.lostRecords:null});
      continue;
    }
    let kind, label, stream, phase=d.phase, channel, epoch;
    if (row.moduleId==='integration.forward' && row.action==='forward.connection.observed' &&
        row.subjectType==='node' && row.subjectId===node && ['connected','disconnected'].includes(phase) &&
        id.test(c.sourceId??'') && /^epoch:[1-9][0-9]*$/.test(c.requestId??'')) {
      kind='center';stream=c.sourceId;epoch=BigInt(c.requestId.slice(6));label=[...(byNode.get(node)??[])].slice(0,2).join('、')||'节点名称未核验';
    } else if (row.moduleId==='integration.forward.protocol' &&
        ['protocol.event.problem','protocol.event.observed'].includes(row.action) &&
        row.subjectType==='channel' && d.protocolEventKind==='channel' && ['iec104','iec61850'].includes(d.protocol) &&
        ['disconnected','error','running'].includes(phase) && id.test(d.sourceBootId??'')) {
      channel=row.subjectId;
      const key=soeChannelKey(node,channel);
      if (!names.has(key)) continue; // Catalog contains authorized collection channels; do not guess direction.
      kind='source';stream=d.sourceBootId;label=names.get(key)||'采集通道名称未核验';
    } else continue;
    if (!id.test(c.configRevision??'')) continue;
    const lane=JSON.stringify([kind,node,channel??null]);
    const fence=JSON.stringify([stream,c.configRevision]);
    const broken=phase==='disconnected'||phase==='error';
    const old=pending.get(lane);
    if (broken) {
      if (old?.fence===fence) continue;
      const incident={id:row.auditId,kind,name:label,node,channel,start,end:null,fence,epoch};
      latest.set(lane,incident);pending.set(lane,incident);
    } else if (old?.fence===fence && start>old.start && (kind!=='center' || epoch>old.epoch)) {
      pending.delete(lane);latest.set(lane,{...old,end:start});
    }
  }
  return [...latest.values(),...gaps.values()].sort((a,b)=>b.start-a.start);
}
export function confirmedBackfill(sample, incident) {
  if (incident?.kind!=='center' || !Number.isFinite(incident.end) || sample?.nodeId!==incident.node) return false;
  const received=eventInstantMillis(sample.event?.receivedTime), ingested=eventInstantMillis(sample.centerIngestedAt);
  return received>=incident.start && received<incident.end && ingested>=incident.end;
}
