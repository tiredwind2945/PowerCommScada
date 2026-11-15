import React from 'react';
import {protocolIncidentRows,protocolPhaseLabel} from './protocol-incidents.mjs';
import {auditDisplayTime,auditReasonLabel,auditDetailText} from './audit-presentation.mjs';
export function ProtocolIncidentSummary({rows,sourceId,hasMore,offset}){
  const events=protocolIncidentRows(rows,sourceId);if(!events.length)return null;
  return <section className="pc-iam-protocol-incident" aria-label="协议故障关联"><p>同次运行关联 · {events.length} 条{hasMore?' · 尚有记录未读取':''}</p><ol>{events.map(row=><li key={row.auditId}><time>{auditDisplayTime(row.occurredAt,offset)}</time>{' · '}{protocolPhaseLabel(row.details.phase)}{row.context?.reasonCode!=='none'&&` · ${auditReasonLabel(row.context?.reasonCode)}`}<small>{auditDetailText(row.details.protocolEventKind,'protocolEventKind')}{' · '}{auditDetailText(row.details.completionEvidence,'completionEvidence')}</small></li>)}</ol><p>按源事件序号排列；关联表示同一通道运行代次，状态恢复不代表根因已关闭。</p></section>;
}
