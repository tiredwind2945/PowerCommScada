const rateLabels = [
  ["receivedPointsPerSecond", "接收点事件", "次/秒", "receivedPoints"],
  ["submittedPointsPerSecond", "提交转发请求", "次/秒", "submittedPoints"],
  ["receivedBytesPerSecond", "协议接收", "B/秒", "receivedBytes"],
  ["sentBytesPerSecond", "协议发送", "B/秒", "sentBytes"],
];
const statuses = { "no-runtime": "尚无运行工程", idle: "没有启用通道", warmup: "窗口预热中", measured: "服务端采样", overflow: "累计计数超出范围" };
const integer = (value) => typeof value === "string" && /^\d+$/.test(value) ? BigInt(value).toLocaleString("zh-CN") : "—";

export function metricRate(value) {
  if (typeof value !== "number" || !Number.isFinite(value) || value < 0) return "—";
  if (value > 0 && value < 0.01) return "<0.01";
  return value.toLocaleString("zh-CN", { maximumFractionDigits: 2 });
}

export function RuntimeMetrics({ metrics, system, stale }) {
  const mismatched = metrics && metrics.activeRevision !== system.activeRevision;
  const snapshot = mismatched ? null : metrics;
  const queue = snapshot?.queue;
  const age = snapshot?.sampleAgeMs;
  const label = stale ? "失联 · 最近快照" : mismatched ? "运行配置已变化，等待指标" : statuses[snapshot?.status] || "正在读取指标";
  return <section className="panel management-section management-runtime-metrics" aria-label="运行吞吐与请求队列">
    <div className="panel-heading"><h2>运行吞吐与请求队列</h2><span>{label}</span></div>
    <p>服务每秒采样，目标窗口 10 秒{snapshot && `，当前覆盖 ${(snapshot.elapsedWindowMs / 1000).toFixed(2)} 秒`}。速率使用实际采样间隔；无运行工程或启用通道时显示“—”。</p>
    <div className="stat-grid four">{rateLabels.map(([key, title, unit, counter]) => <div key={key} className="stat-tile"><div><span>{title}</span><strong>{metricRate(snapshot?.rates?.[key])}<small>{unit}</small></strong><span>本运行实例累计 {integer(snapshot?.counters?.[counter])}{counter.endsWith("Bytes") ? " B" : " 次"}</span></div></div>)}</div>
    <div className="management-revisions">
      <div><span>待提交请求</span><strong>{integer(queue?.queued)}</strong></div>
      <div><span>处理中请求</span><strong>{integer(queue?.inFlight)}</strong></div>
      <div><span>启用通道总队列容量</span><strong>{integer(queue?.capacity)}</strong></div>
      <div><span>请求队列占用</span><strong>{typeof queue?.utilization === "number" ? `${metricRate(queue.utilization * 100)}%` : "—"}</strong></div>
    </div>
    <p className="management-metric-context">{snapshot?.sampledAt ? `采样于 ${new Date(snapshot.sampledAt).toLocaleString()} · 响应时样本距今 ${(age / 1000).toFixed(2)} 秒 · 运行实例 ${snapshot.runtimeEpoch}` : "等待可用采样。"}{stale && " 当前显示失联前数据。"}</p>
    <p>接收点事件包含端点交给 Framework 的观测；提交转发请求表示端点受理，目标接收与业务提交需另行确认。协议字节含握手和控制帧。待提交与处理中请求共同占用容量；SOE 持久队列单独展示。</p>
    {snapshot?.counterOverflow && <p role="alert">累计计数溢出，当前汇总和速率不可用；请查看各通道统计。</p>}
  </section>;
}
