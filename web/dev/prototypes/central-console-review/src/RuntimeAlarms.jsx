import React, { useEffect, useMemo, useState } from 'react';
import { CaretDown, CaretRight, MagnifyingGlass, WarningCircle } from '@phosphor-icons/react';
import './OtherPages.css';
import './RuntimeAlarms.css';

// These records are illustrative only; this prototype is not connected to alarms.
const alarms = [
  { id: 1, time: '2026-11-11 10:52:18', name: '1# 主变高压侧电流越限', device: '1# 主变保护装置', level: '重要', status: '未确认', value: '156.8 A', point: '1# A 相电流' },
  { id: 2, time: '2026-11-11 10:46:03', name: '2# 进线开关位置异常', device: '2# 进线测控装置', level: '紧急', status: '未确认', value: '位置异常', point: '2# 开关位置' },
  { id: 3, time: '2026-11-11 10:32:41', name: '3# 母线电压偏低', device: '3# 母线测控装置', level: '一般', status: '已确认', value: '102.6 kV', point: '3# A 相电压' },
  { id: 4, time: '2026-11-11 09:58:12', name: '1# 主变油温偏高', device: '1# 主变保护装置', level: '一般', status: '已确认', value: '78.2 ℃' },
];

export default function RuntimeAlarms({ scenario = 'example', published = true }) {
  const [alarmItems, setAlarmItems] = useState(alarms);
  const [selectedId, setSelectedId] = useState(null);
  useEffect(() => { setAlarmItems(alarms); setSelectedId(null); }, [scenario, published]);
  const selected = alarmItems.find(alarm => alarm.id === selectedId);
  const navigate = (page, alarm) => { setSelectedId(null); window.dispatchEvent(new CustomEvent('prototype-navigate', {detail:{page, point:alarm.point, device:alarm.device}})); };
  const [query, setQuery] = useState('');
  const [level, setLevel] = useState('全部级别');
  const [status, setStatus] = useState('全部状态');
  const [overviewExpanded, setOverviewExpanded] = useState(true);
  const [pageSize, setPageSize] = useState(10);
  const [page, setPage] = useState(1);
  const [jumpPage, setJumpPage] = useState('');
  const [jumpError, setJumpError] = useState('');
  const filtered = useMemo(() => alarmItems.filter(alarm =>
    (level === '全部级别' || alarm.level === level) &&
    (status === '全部状态' || alarm.status === status) &&
    `${alarm.name} ${alarm.device}`.toLowerCase().includes(query.trim().toLowerCase())
  ), [alarmItems, query, level, status]);
  const pages = Math.ceil(filtered.length / pageSize);
  const current = pages ? Math.min(page, pages) : 0;
  const changePage = next => { setPage(next); setJumpPage(''); setJumpError(''); };
  const resetPage = () => changePage(1);
  const handleJump = event => {
    event.preventDefault();
    const requested = Number(jumpPage);
    if (!/^[0-9]+$/.test(jumpPage) || !Number.isSafeInteger(requested) || requested < 1 || requested > pages) {
      setJumpError(`请输入 1 到 ${pages} 的整数`);
      return;
    }
    changePage(requested);
  };
  const summary = [
    ['当前告警', alarmItems.length],
    ['未确认', alarmItems.filter(alarm => alarm.status === '未确认').length],
    ['已确认', alarmItems.filter(alarm => alarm.status === '已确认').length],
    ['紧急', alarmItems.filter(alarm => alarm.level === '紧急').length],
    ['重要', alarmItems.filter(alarm => alarm.level === '重要').length],
    ['一般', alarmItems.filter(alarm => alarm.level === '一般').length],
  ];

  if (scenario !== 'example' || !published) return <div className="oc-page runtime-alarms"><h1>运行告警</h1><section className="alarm-empty-card"><h2>暂无演示告警</h2><p>当前是空工程演示，原型没有连接现场，也不会自动产生告警。可切换示例工程体验告警查看与确认。</p><button className="oc-button" onClick={() => window.dispatchEvent(new CustomEvent('prototype-set-scenario', {detail:{scenario:'example'}}))}>体验示例工程</button></section></div>;
  return <div className="oc-page runtime-alarms">
    <section className="alarm-overview" aria-label="告警总览">
      <h1>运行告警</h1>
      <div className="alarm-overview-heading"><div><h2><button type="button" className="alarm-overview-toggle" aria-expanded={overviewExpanded} aria-controls="alarm-summary" onClick={() => setOverviewExpanded(expanded => !expanded)}>总览 {overviewExpanded ? <CaretDown size={16} aria-hidden="true"/> : <CaretRight size={16} aria-hidden="true"/>}</button></h2><span>全部告警，不随筛选变化</span></div><span className="oc-demo">演示数据</span></div>
      <div id="alarm-summary" className="oc-summary alarm-summary" hidden={!overviewExpanded}>{summary.map(([label, count]) => <div key={label}><span>{label}</span><strong>{count} <small>条</small></strong></div>)}</div>
    </section>
    <div className="oc-list-head">
      <div><h2>当前告警</h2><span>共 {filtered.length} 条</span></div>
      <div className="oc-filters">
        <label className="oc-search"><MagnifyingGlass size={17}/><input aria-label="搜索告警名称或装置" placeholder="搜索告警名称或装置" value={query} onChange={event => { setQuery(event.target.value); resetPage(); }}/></label>
        <select aria-label="筛选告警级别" value={level} onChange={event => { setLevel(event.target.value); resetPage(); }}><option>全部级别</option><option>紧急</option><option>重要</option><option>一般</option></select>
        <select aria-label="筛选确认状态" value={status} onChange={event => { setStatus(event.target.value); resetPage(); }}><option>全部状态</option><option>未确认</option><option>已确认</option></select>
      </div>
    </div>
    <div className="oc-table-wrap"><table className="oc-table alarm-table">
      <thead><tr><th>发生时间</th><th>告警内容</th><th>所属装置</th><th>级别</th><th>当前值</th><th>确认状态</th><th>操作</th></tr></thead>
      <tbody>{filtered.slice((current - 1) * pageSize, current * pageSize).map(alarm => <tr key={alarm.id}>
        <td>{alarm.time}</td><td className="oc-strong">{alarm.name}</td><td>{alarm.device}</td>
        <td><span className={`alarm-level ${alarm.level === '紧急' ? 'urgent' : alarm.level === '重要' ? 'important' : 'normal'}`}><WarningCircle size={15}/>{alarm.level}</span></td>
        <td>{alarm.value}</td><td><span className={alarm.status === '未确认' ? 'alarm-unacknowledged' : 'alarm-acknowledged'}>{alarm.status}</span></td><td><button className="oc-text-button" onClick={() => setSelectedId(alarm.id)}>详情</button></td>
      </tr>)}</tbody>
    </table>{!filtered.length && <div className="oc-empty">没有找到符合条件的告警</div>}</div>
    {selected && <section className="alarm-detail" aria-label="告警详情"><div className="alarm-detail-head"><div><h2>告警详情</h2><span>示例数据 · 不连接现场</span></div><button className="oc-button" onClick={() => setSelectedId(null)}>关闭</button></div><div className="alarm-detail-grid"><div><span>告警内容</span><strong>{selected.name}</strong></div><div><span>所属装置</span><strong>{selected.device}</strong></div><div><span>发生时间</span><strong>{selected.time}</strong></div><div><span>发生状态</span><strong>发生中（示例）</strong></div><div><span>确认状态</span><strong>{selected.status}</strong></div><div><span>关联点位</span><strong>{selected.point || '示例未关联'}</strong></div></div><div className="alarm-detail-actions">{selected.status === '未确认' && <button className="oc-primary" onClick={() => setAlarmItems(items => items.map(item => item.id === selected.id ? {...item, status:'已确认'} : item))}>模拟确认</button>}{selected.point && <><button className="oc-button" onClick={() => navigate('实时点位', selected)}>查看实时点位</button><button className="oc-button" onClick={() => navigate('历史数据', selected)}>查看历史</button></>}<span>确认仅影响本次原型演示。</span></div></section>}
    <nav className="oc-pagination" aria-label="告警列表分页">
      <span className="oc-pagination-info" aria-live="polite">共 {filtered.length} 条 · 第 {current} / {pages} 页</span>
      <div className="oc-pagination-controls">
        <label className="oc-page-size">每页 <select aria-label="每页告警数" value={pageSize} onChange={event => { setPageSize(Number(event.target.value)); resetPage(); }}>{[10, 20, 50, 100].map(size => <option key={size} value={size}>{size} 条</option>)}</select></label>
        <button className="oc-button" disabled={current <= 1} onClick={() => changePage(current - 1)}>上一页</button>
        <button className="oc-button" disabled={!pages || current === pages} onClick={() => changePage(current + 1)}>下一页</button>
        <form className="oc-page-jump" onSubmit={handleJump} noValidate>
          <label htmlFor="alarm-page-jump">跳至</label><input id="alarm-page-jump" className="oc-page-jump-input" type="text" inputMode="numeric" value={jumpPage} onChange={event => { setJumpPage(event.target.value); setJumpError(''); }} disabled={!pages} aria-invalid={Boolean(jumpError)} aria-describedby={jumpError ? 'alarm-page-jump-error' : undefined}/><span>页</span><button className="oc-button" type="submit" disabled={!pages}>跳转</button>
          {jumpError && <span id="alarm-page-jump-error" className="oc-page-jump-error" role="alert">{jumpError}</span>}
        </form>
      </div>
    </nav>
    <p className="alarm-footnote">示例告警，仅供界面评审；告警规则在工程配置中维护。</p>
  </div>;
}
