import { useEffect, useRef, useState } from "react";

const field = (value) => value == null ? "—" : String(value);

function eventTime(value) {
  if (!value || !/^-?\d+$/.test(value.seconds)) return "—";
  const milliseconds = Number(value.seconds) * 1000 + Math.floor((value.nanos || 0) / 1000000);
  const date = new Date(milliseconds);
  return Number.isFinite(date.getTime()) ? date.toISOString() : "—";
}

export function EventQueueBrowser({ client, disabled }) {
  const [page, setPage] = useState(null);
  const [cursor, setCursor] = useState("0");
  const [history, setHistory] = useState([]);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState(null);
  const [feedback, setFeedback] = useState("");
  const sequence = useRef(0);

  useEffect(() => {
    sequence.current += 1;
    setPage(null); setCursor("0"); setHistory([]); setBusy(false); setError(null); setFeedback("");
    return () => { sequence.current += 1; };
  }, [client]);

  async function load(nextCursor, nextHistory) {
    const request = ++sequence.current;
    setBusy(true); setError(null); setFeedback("");
    try {
      const result = await client.eventQueue(nextCursor, 50);
      if (request !== sequence.current) return;
      setPage(result); setCursor(nextCursor); setHistory(nextHistory);
      setFeedback(`已读取 ${result.items.length} 条本地持久事件。`);
    } catch (failure) {
      if (request === sequence.current) setError(failure);
    } finally {
      if (request === sequence.current) setBusy(false);
    }
  }

  function exportPage() {
    const data = { exportedAt: new Date().toISOString(), after: cursor, ...page };
    const url = URL.createObjectURL(new Blob([JSON.stringify(data, null, 2)], { type: "application/json" }));
    const link = document.createElement("a");
    link.href = url; link.download = `forwarder-soe-after-${cursor}.json`; link.click();
    window.setTimeout(() => URL.revokeObjectURL(url), 1000);
    setFeedback(`已导出当前页 ${page.items.length} 条事件。导出不确认或删除队列记录。`);
  }

  const blocked = disabled || busy;
  return <section className="panel management-section">
    <div className="panel-heading"><h2>持久事件记录</h2><span>每页最多 50 条</span></div>
    <p>手动读取本地已落盘的 SOE。队列可能在纳管确认后变化；分页记录不是全队列的一致性快照。</p>
    <div className="management-row-actions">
      <button className="primary-button" disabled={blocked} onClick={() => load(cursor, history)}>{busy ? "正在读取…" : page ? "刷新当前页" : "读取事件"}</button>
      <button className="ghost-button" disabled={blocked || !page} onClick={() => load("0", [])}>从头读取</button>
      <button className="ghost-button" disabled={blocked || !page?.items.length} onClick={exportPage}>导出当前页 JSON</button>
    </div>
    {error && <div className="feedback-banner management-error" role="alert"><span>{error.message}{error.code && <small> · {error.code}</small>}{error.traceId && <small> · 追踪 ID：{error.traceId}</small>}</span></div>}
    {feedback && <p role="status">{feedback}</p>}
    {page && <>
      <div className="data-table-scroll"><table className="semantic-table management-table">
        <thead><tr><th>队列序号</th><th>点位 / 事件</th><th>值 / 品质</th><th>源时间 / 接收时间（UTC）</th><th>有效配置</th><th>详情</th></tr></thead>
        <tbody>{page.items.map((row) => <tr key={row.queueId}>
          <td>{row.queueId}</td>
          <td>{field(row.event.pointId)}<br/><small>{row.event.eventId}</small></td>
          <td>{field(row.event.value?.value)}<br/><small>{field(row.event.quality?.validity)}</small></td>
          <td>{eventTime(row.event.sourceTime)}<br/><small>{eventTime(row.event.receivedTime)}</small></td>
          <td>{field(row.configRevision)}</td>
          <td><details><summary>查看原始记录</summary><pre>{JSON.stringify(row, null, 2)}</pre></details></td>
        </tr>)}</tbody>
      </table>{!page.items.length && <div className="table-empty">此游标之后暂无已持久事件；没有删除或确认任何记录。</div>}</div>
      <div className="management-pager"><span>游标 {cursor} → {page.nextAfterId} · 本页 {page.items.length} 条</span>
        <button className="ghost-button" disabled={blocked || !history.length} onClick={() => load(history[history.length - 1], history.slice(0, -1))}>上一页事件</button>
        <button className="ghost-button" disabled={blocked || !page.hasMore} onClick={() => load(page.nextAfterId, [...history, cursor])}>下一页事件</button>
      </div>
    </>}
  </section>;
}
