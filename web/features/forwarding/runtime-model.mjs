import {validId, validVersion} from './model.mjs';
export function validateRuntime(body, projectId, revisionId) {
  if(body?.schemaVersion!==1 || body.projectId!==projectId || body.revisionId!==revisionId || !Array.isArray(body.nodes) || body.nodes.length>128) throw Error('运行观测与已发布版本不一致，请重新读取。');
  const seen=new Set();
  for(const node of body.nodes) {
    const o=node.observation;
    if(!validId(node.nodeId)||seen.has(node.nodeId)||!o||!['current','stale','unknown'].includes(o.status)||!Number.isInteger(o.validForMillis)||o.validForMillis<0||o.validForMillis>6000||!Array.isArray(node.outputs)||node.outputs.length>128)throw Error('运行观测范围无效。');
    seen.add(node.nodeId);
    if(o.status==='current' && (!o.validForMillis||o.evidence?.nodeId!==node.nodeId||o.evidence?.projectId!==projectId||o.evidence?.configRevision!==revisionId))throw Error('运行观测版本无法核验。');
    if(!Array.isArray(o.runtimeStatistics)||o.runtimeStatistics.length>1280)throw Error('运行统计无效。');
    for(const output of node.outputs)if(!validId(output.destinationId)||!validId(output.channelId))throw Error('转发目标身份无效。');
    for(const row of o.runtimeStatistics) {
      if(!validId(row.channelId)||!validVersion(row.generation)||!['running','connecting','initializing','starting','disconnected','error','stopped','stopping','unavailable'].includes(row.state)||!['receivedPoints','submittedRequests','completedRequests','failedRequests'].every(k=>validVersion(row[k]))||!Number.isInteger(row.queuedRequests)||row.queuedRequests<0)throw Error('运行统计字段无效。');
      for(const time of [row.lastReceiveTime,row.lastSubmitTime,row.udp?.lastSendTime ?? null])if(time!==null&&(typeof time!=='string'||!Number.isFinite(Date.parse(time))))throw Error('运行统计时间无效。');
      if(row.udp!==null&&(!validVersion(row.udp?.sentDatagrams)||!validVersion(row.udp?.rejectedRequests)))throw Error('UDP 发送统计无效。');
    }
  }
  return body;
}

// Keep process state separate from evidence that no output has been accepted.
export function outputDisplayState(row) {
  if (!row || row.state !== 'running') return row?.state;
  const failed = BigInt(row.udp?.rejectedRequests ?? row.failedRequests ?? '0');
  const sent = BigInt(row.udp?.sentDatagrams ?? row.submittedRequests ?? '0');
  return failed > 0n && sent === 0n ? 'outputBlocked' : row.state;
}
