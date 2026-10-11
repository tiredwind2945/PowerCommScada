import {useState} from 'react';
import {storageBytes} from './storageMaintenance.mjs';

const display = value => value == null ? '—' : String(value);
const evidenceNames = {localModelUpdated: '本地模型已更新', protocolSubmitted: '协议已提交', protocolConfirmed: '协议已确认'};

export function ForwardQueueStatus({snapshot, stale}) {
  const [offset, setOffset] = useState(0);
  const targets = Array.isArray(snapshot?.targets) ? snapshot.targets : [];
  const pageOffset = Math.min(offset, Math.max(0, Math.ceil(targets.length / 25) - 1) * 25);
  const receipt = snapshot?.lastCompletion;
  return <section className="panel management-section">
    <div className="panel-heading"><h2>普通转发持久补发队列</h2><span>{stale ? '最近快照 · 连接异常' : !snapshot ? '正在读取' : snapshot.ready ? '队列已就绪' : '队列未就绪'}</span></div>
    <p>本地 SQLite 提交后才进入补发，按目标顺序重试，重试可能重复。完成依据协议现有证据，不代表目标业务已持久提交，也不保证恰好一次。此队列与 SOE、内存请求队列分别统计。</p>
    {snapshot && <>
      <div className="management-revisions"><div><span>总记录 / 容量</span><strong>{display(snapshot.count)} / {display(snapshot.maximumRequests)} 条</strong></div><div><span>当前配置 / 旧配置</span><strong>{display(snapshot.activeCount)} / {display(snapshot.quarantinedCount)} 条</strong></div><div><span>正文 / 容量</span><strong>{storageBytes(snapshot.bytes)} / {storageBytes(snapshot.maximumBytes)}</strong></div><div><span>正在补发 / 本次运行拒绝</span><strong>{display(snapshot.inFlight)} / {display(snapshot.rejectedThisProcess)}</strong></div></div>
      <p>每个目标最多 {display(snapshot.maximumPerTarget)} 条。配置变更后旧队列保留，不跨配置发送。人工隔离损坏记录 {display(snapshot.isolatedCount)} 条，原文继续计入容量。</p>
      {snapshot.lastError && <p role="alert">补发队列：{display(snapshot.lastError)}</p>}
      {receipt ? <p>最近完成记录 {display(receipt.id)} · 目标通道 {display(receipt.channelId)} · 证据：{evidenceNames[receipt.evidence] ?? display(receipt.evidence)} · {display(receipt.time)}</p> : <p>尚无补发完成证据。</p>}
      <details><summary>查看当前队列作用域与完成记录</summary><pre>{JSON.stringify({activeScope: snapshot.activeScope, lastCompletion: receipt, semantics: snapshot.semantics}, null, 2)}</pre></details>
      <div className="data-table-scroll"><table className="semantic-table management-table"><thead><tr><th>目标状态序号</th><th>服务器目标状态</th></tr></thead><tbody>{targets.slice(pageOffset, pageOffset + 25).map((target, index) => <tr key={pageOffset + index}><td>{pageOffset + index + 1}</td><td><pre>{JSON.stringify(target, null, 2)}</pre></td></tr>)}</tbody></table>{!targets.length && <div className="table-empty">当前没有目标补发状态。</div>}</div>
      <div className="management-pager"><span>目标 {targets.length} 项 · 每页最多 25 项</span><button className="ghost-button" disabled={!pageOffset} onClick={() => setOffset(Math.max(0, pageOffset - 25))}>上一页目标</button><button className="ghost-button" disabled={pageOffset + 25 >= targets.length} onClick={() => setOffset(pageOffset + 25)}>下一页目标</button></div>
    </>}
  </section>;
}
