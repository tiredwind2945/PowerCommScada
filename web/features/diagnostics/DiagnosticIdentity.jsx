import React, {useState} from 'react';

export function DiagnosticIdentity({pointId}) {
  const [message, setMessage] = useState('');
  async function copy() {
    try {
      if (!globalThis.navigator?.clipboard) throw new Error('clipboard unavailable');
      await globalThis.navigator.clipboard.writeText(pointId);setMessage('逻辑点 ID 已复制。');
    } catch {setMessage('复制未完成，可选中逻辑点 ID 后手动复制。');}
  }
  return <div className="pc-diag-identity">
    <label><span>逻辑点 ID</span><input className="pc-control" aria-label="所选逻辑点 ID" value={pointId} readOnly onFocus={event => event.target.select()}/></label>
    <button className="pc-control pc-control--compact" type="button" onClick={copy}>复制点位 ID</button>
    {message && <span role="status">{message}</span>}
  </div>;
}
