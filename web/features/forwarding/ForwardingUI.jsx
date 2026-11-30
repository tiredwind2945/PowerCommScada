import React from 'react';
export function ForwardingUnknownSave({operationId, busy, onVerify, onCopy}) {
  return <div className="pc-forwarding-actions"><button type="button" aria-label={`复制操作 ID ${operationId}`} onClick={onCopy}>复制操作 ID</button><button type="button" disabled={busy} onClick={onVerify}>查询原转发保存操作</button></div>;
}
