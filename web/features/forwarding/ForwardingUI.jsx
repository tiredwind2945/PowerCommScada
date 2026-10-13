import React from 'react';
export function ForwardingUnknownSave({operationId, busy, onVerify, onCopy}) {
  return <div className="pc-forwarding-warning"><p>保存结果尚未确认。操作 <code tabIndex="0" style={{userSelect: 'all'}}>{operationId}</code></p><button type="button" onClick={onCopy}>复制操作 ID</button><button type="button" disabled={busy} onClick={onVerify}>查询原转发保存操作</button></div>;
}
