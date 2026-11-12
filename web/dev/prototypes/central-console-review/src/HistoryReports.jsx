import React, { useEffect, useState } from 'react';
import { ChartBar, FileArrowDown, FileText, MagnifyingGlass, Printer } from '@phosphor-icons/react';
import './OtherPages.css';
import './HistoryReports.css';

const historyRows = [
  { point: '1# A 相电压', device: '1# 主变保护装置', time: '2026-11-11 10:00', value: '110.2', unit: 'kV' },
  { point: '1# A 相电压', device: '1# 主变保护装置', time: '2026-11-11 09:00', value: '110.1', unit: 'kV' },
  { point: '1# A 相电压', device: '1# 主变保护装置', time: '2026-11-11 08:00', value: '110.3', unit: 'kV' },
  { point: '2# A 相电流', device: '2# 进线测控装置', time: '2026-11-11 10:00', value: '125.4', unit: 'A' },
  { point: '2# A 相电流', device: '2# 进线测控装置', time: '2026-11-11 09:00', value: '124.9', unit: 'A' },
];
const points = [...new Set(historyRows.map(row => row.point))];
const reportTypes = [
  { name: '定时报数', description: '查看点位在指定时刻的数值' },
  { name: '遥测日 / 月统计', description: '查看遥测数据的统计结果' },
  { name: '告警明细', description: '查看时间范围内的告警记录' },
  { name: 'SOE 明细', description: '查看时间范围内的事件记录' },
];
const sampleReportRows = {
  '定时报数': { heads: ['时间', '点位名称', '所属装置', '数值', '质量'], rows: [['2026-11-11 10:00', '1# A 相电压', '1# 主变保护装置', '110.2 kV', '正常'], ['2026-11-11 09:00', '1# A 相电压', '1# 主变保护装置', '110.1 kV', '正常']] },
  '遥测日 / 月统计': { heads: ['统计周期', '点位名称', '最小值', '最大值', '平均值'], rows: [['2026-11-11', '1# A 相电压', '109.8 kV', '110.4 kV', '110.2 kV'], ['2026-11-11', '2# A 相电流', '123.6 A', '126.1 A', '124.9 A']] },
  '告警明细': { heads: ['发生时间', '告警名称', '所属装置', '级别', '状态'], rows: [['2026-11-11 09:16', '1# 电压越限', '1# 主变保护装置', '一般', '已恢复']] },
  'SOE 明细': { heads: ['发生时间', '事件名称', '所属装置', '状态', '来源'], rows: [['2026-11-11 08:36', '2# 开关位置变化', '2# 进线测控装置', '合位', '采集装置']] },
};
const sampleMonthlyRows = { heads: ['统计周期', '点位名称', '最小值', '最大值', '平均值'], rows: [['2026-11', '1# A 相电压', '108.7 kV', '111.3 kV', '110.0 kV'], ['2026-11', '2# A 相电流', '120.4 A', '128.8 A', '124.6 A']] };
const contextName = value => typeof value === 'string' ? value : value?.name || value?.pointName || value?.deviceName || '';
function RangeFields({ from, to, setFrom, setTo }) {
  return <><label>开始时间<input type="datetime-local" value={from} onChange={e => setFrom(e.target.value)}/></label><label>结束时间<input type="datetime-local" value={to} onChange={e => setTo(e.target.value)}/></label></>;
}
function PointSelect({ value, onChange, all = false }) {
  return <label>选择点位<select value={value} onChange={e => onChange(e.target.value)}>{all && <option value="">全部示例点位</option>}{value && !points.includes(value) && <option value={value}>{value}（暂无示例记录）</option>}{points.map(point => <option key={point}>{point}</option>)}</select></label>;
}
function Trend({ rows }) {
  const sorted = [...rows].sort((a, b) => a.time.localeCompare(b.time));
  const values = sorted.map(row => Number(row.value));
  const min = Math.min(...values), max = Math.max(...values), span = max - min || 1;
  const coords = sorted.map((row, i) => ({ ...row, x: sorted.length === 1 ? 300 : 50 + i * 500 / (sorted.length - 1), y: 130 - (Number(row.value) - min) / span * 90 }));
  return <div className="hr-trend"><div className="hr-trend-caption"><strong>{sorted[0].point}</strong><span>单位：{sorted[0].unit} · 示例趋势</span></div><svg viewBox="0 0 600 180" role="img" aria-label={`${sorted[0].point} 历史示例趋势，共 ${sorted.length} 条记录`}><line x1="50" y1="40" x2="550" y2="40"/><line x1="50" y1="85" x2="550" y2="85"/><line x1="50" y1="130" x2="550" y2="130"/><text x="44" y="44" textAnchor="end">{max.toFixed(1)}</text><text x="44" y="134" textAnchor="end">{min.toFixed(1)}</text>{coords.length > 1 && <polyline points={coords.map(c => `${c.x},${c.y}`).join(' ')}/>} {coords.map(c => <g key={c.time}><circle cx={c.x} cy={c.y} r="4"><title>{c.time}：{c.value} {c.unit}</title></circle><text x={c.x} y="155" textAnchor="middle">{c.time.slice(11)}</text></g>)}</svg></div>;
}
export function HistoryPage() {
  const [from, setFrom] = useState('2026-11-11T08:00');
  const [to, setTo] = useState('2026-11-11T11:00');
  const [point, setPoint] = useState(points[0]);
  const [result, setResult] = useState(null);
  const [view, setView] = useState('trend');
  const [error, setError] = useState('');
  const [context, setContext] = useState('');
  const [page, setPage] = useState(1);
  const [pageSize, setPageSize] = useState(10);
  const [jumpPage, setJumpPage] = useState('');
  const [jumpError, setJumpError] = useState('');
  useEffect(() => {
    const onNavigate = e => {
      const detail = e.detail || {};
      const pointName = contextName(detail.point), deviceName = contextName(detail.device);
      if (detail.page && detail.page !== '历史数据') return;
      if (!pointName && !deviceName) return;
      const match = pointName || historyRows.find(row => row.device === deviceName)?.point;
      if (match) setPoint(match);
      else setPoint(deviceName);
      setContext(pointName ? `已带入点位：${pointName}` : `已带入装置：${deviceName}${match ? '，请选择要查询的点位' : '（暂无示例点位）'}`);
      setResult(null); setError('');
    };
    window.addEventListener('prototype-navigate', onNavigate);
    return () => window.removeEventListener('prototype-navigate', onNavigate);
  }, []);
  const rows = result?.rows || [];
  const pages = Math.ceil(rows.length / pageSize);
  const current = pages ? Math.min(page, pages) : 0;
  const changePage = next => { setPage(next); setJumpPage(''); setJumpError(''); };
  const jump = e => {
    e.preventDefault();
    const requested = Number(jumpPage);
    if (!/^[0-9]+$/.test(jumpPage) || !Number.isSafeInteger(requested) || requested < 1 || requested > pages) { setJumpError(`请输入 1 到 ${pages} 的整数`); return; }
    changePage(requested);
  };
  const search = e => {
    e.preventDefault();
    if (!from || !to || from > to) { setError('请选择有效的开始和结束时间。'); return; }
    setError('');
    setResult({ point, from, to, rows: historyRows.filter(row => row.point === point && row.time.replace(' ', 'T') >= from && row.time.replace(' ', 'T') <= to) });
    changePage(1);
  };
  const preset = start => { setFrom(start); setTo('2026-11-11T11:00'); };
  return <div className="oc-page hr-page hr-history">
    <h1>历史数据</h1>
    <form className="hr-filter-card" onSubmit={search}>
      <div className="hr-filter-heading"><div><h2>查询条件</h2><p>示例数据仅覆盖 2026-11-11 08:00–10:00</p></div><span className="oc-demo">演示数据</span></div>
      {context && <p className="hr-context" role="status">{context}</p>}
      <div className="hr-presets"><span>常用时间</span><button type="button" onClick={() => preset('2026-11-11T10:00')}>近 1 小时</button><button type="button" onClick={() => preset('2026-11-11T00:00')}>当天</button><button type="button" onClick={() => preset('2026-11-05T00:00')}>近 7 天</button><small>以示例时间为准</small></div>
      <div className="hr-filter-grid"><RangeFields from={from} to={to} setFrom={setFrom} setTo={setTo}/><PointSelect value={point} onChange={value => { setPoint(value); setContext(''); }}/><button className="oc-primary hr-submit" type="submit"><MagnifyingGlass size={16}/>查询</button></div>
      {error && <p className="hr-error" role="alert">{error}</p>}
    </form>
    <div className="oc-list-head hr-result-heading"><div><h2>查询结果</h2>{result && <span>共 {rows.length} 条</span>}</div>{result && <div className="hr-view-switch" role="group" aria-label="结果展示方式"><button type="button" aria-pressed={view === 'trend'} onClick={() => setView('trend')}>趋势</button><button type="button" aria-pressed={view === 'table'} onClick={() => setView('table')}>明细</button></div>}</div>
    {!result ? <div className="hr-placeholder"><ChartBar size={28}/><strong>选择点位和时间后查询</strong><span>查询结果将在这里展示</span></div> : <><div className="hr-result-note">{result.point} · {result.from.replace('T', ' ')} 至 {result.to.replace('T', ' ')} · 示例数据</div>{!rows.length ? <div className="hr-placeholder"><strong>没有匹配的示例记录</strong><span>请调整点位或时间范围后重试</span></div> : view === 'trend' ? <Trend rows={rows}/> : <><div className="oc-table-wrap"><table className="oc-table hr-table"><thead><tr><th>序号</th><th>时间</th><th>点位名称</th><th>所属装置</th><th>数值</th><th>质量</th></tr></thead><tbody>{rows.slice((current - 1) * pageSize, current * pageSize).map((row, i) => <tr key={`${row.point}-${row.time}-${i}`}><td>{(current - 1) * pageSize + i + 1}</td><td>{row.time}</td><td className="oc-strong">{row.point}</td><td>{row.device}</td><td>{row.value} {row.unit}</td><td><span className="oc-quality">● <span>正常</span></span></td></tr>)}</tbody></table></div><nav className="oc-pagination hr-history-pagination" aria-label="历史数据分页"><span aria-live="polite">共 {rows.length} 条 · 第 {current} / {pages} 页</span><div className="hr-history-pagination-controls"><label className="hr-history-page-size">每页 <select aria-label="每页记录数" value={pageSize} onChange={e => { setPageSize(Number(e.target.value)); changePage(1); }}>{[10, 20, 50, 100].map(size => <option key={size} value={size}>{size} 条</option>)}</select></label><button className="oc-button" disabled={current <= 1} onClick={() => changePage(current - 1)}>上一页</button><button className="oc-button" disabled={!pages || current === pages} onClick={() => changePage(current + 1)}>下一页</button><form className="hr-history-page-jump" onSubmit={jump} noValidate><label htmlFor="hr-history-jump">跳至</label><input id="hr-history-jump" type="text" inputMode="numeric" value={jumpPage} onChange={e => { setJumpPage(e.target.value); setJumpError(''); }} disabled={!pages} aria-invalid={Boolean(jumpError)} aria-describedby={jumpError ? 'hr-history-jump-error' : undefined}/><span>页</span><button className="oc-button" type="submit" disabled={!pages}>跳转</button>{jumpError && <span id="hr-history-jump-error" className="hr-history-jump-error" role="alert">{jumpError}</span>}</form></div></nav></>}</>}
  </div>;
}
export function ReportsPage() {
  const [type, setType] = useState(reportTypes[0].name);
  const [from, setFrom] = useState('2026-11-11T08:00');
  const [to, setTo] = useState('2026-11-11T11:00');
  const [date, setDate] = useState('2026-11-11');
  const [time, setTime] = useState('10:00');
  const [period, setPeriod] = useState('日');
  const [month, setMonth] = useState('2026-11');
  const [point, setPoint] = useState('');
  const [query, setQuery] = useState('');
  const [result, setResult] = useState(null);
  const [error, setError] = useState('');
  const [notice, setNotice] = useState('');
  const [context, setContext] = useState('');
  useEffect(() => {
    const onNavigate = e => {
      const detail = e.detail || {};
      if (detail.page !== '报表') return;
      const pointName = contextName(detail.point), deviceName = contextName(detail.device);
      if (!pointName && !deviceName) return;
      const match = pointName || historyRows.find(row => row.device === deviceName)?.point || deviceName;
      setPoint(match); setType('定时报数'); setResult(null); setError(''); setNotice('');
      setContext(pointName ? `已带入点位：${pointName}` : `已带入装置：${deviceName}${points.includes(match) ? '，请选择要报数的点位' : '（暂无示例点位）'}`);
    };
    window.addEventListener('prototype-navigate', onNavigate);
    return () => window.removeEventListener('prototype-navigate', onNavigate);
  }, []);
  const timed = type === '定时报数', stats = type === '遥测日 / 月统计';
  const changeType = next => { if (next === type) return; setType(next); setResult(null); setError(''); setNotice(''); setContext(''); };
  const generate = e => {
    e.preventDefault();
    if ((!timed && !stats && (!from || !to || from > to)) || (timed && (!date || !time)) || (stats && (period === '日' ? !date : !month))) { setError('请填写有效的生成条件。'); return; }
    setError(''); setNotice('');
    const sample = stats && period === '月' ? sampleMonthlyRows : sampleReportRows[type];
    const q = query.trim().toLowerCase();
    const rows = sample.rows.filter(row => {
      if (timed) return row[0] === `${date} ${time}` && (!point || row[1] === point);
      if (stats) return row[0].startsWith(period === '日' ? date : month) && (!point || row[1] === point);
      return row[0].replace(' ', 'T') >= from && row[0].replace(' ', 'T') <= to && row.join(' ').toLowerCase().includes(q);
    });
    const conditions = timed ? `${date} ${time} · ${point || '全部示例点位'}` : stats ? `${period}统计 · ${period === '日' ? date : month} · ${point || '全部示例点位'}` : `${from.replace('T', ' ')} 至 ${to.replace('T', ' ')}${query.trim() ? ` · 关键词：${query.trim()}` : ''}`;
    setResult({ type, conditions, heads: sample.heads, rows });
  };
  return <div className="oc-page hr-page hr-report">
    <div className="hr-report-head"><h1>报表</h1><h2>选择报表类型</h2><span className="oc-demo">演示数据</span></div>
    <div className="hr-report-types" role="group" aria-label="选择报表类型">{reportTypes.map(item => <button type="button" className={'hr-type' + (type === item.name ? ' selected' : '')} aria-pressed={type === item.name} onClick={() => changeType(item.name)} key={item.name}><span className="hr-type-icon">{item.name.includes('统计') ? <ChartBar size={21}/> : <FileText size={21}/>}</span><span><strong>{item.name}</strong><small>{item.description}</small></span></button>)}</div>
    <form className="hr-filter-card" onSubmit={generate}><div className="hr-filter-heading"><div><h2>生成条件</h2><p>示例记录集中在 2026-11，生成结果仅供演示</p></div></div>{context && <p className="hr-context" role="status">{context}</p>}<div className="hr-filter-grid">{timed ? <><label>报数日期<input type="date" value={date} onChange={e => setDate(e.target.value)}/></label><label>报数时刻<input type="time" value={time} onChange={e => setTime(e.target.value)}/></label><PointSelect all value={point} onChange={value => { setPoint(value); setContext(''); }}/></> : stats ? <><label>统计周期<select value={period} onChange={e => setPeriod(e.target.value)}><option value="日">按日</option><option value="月">按月</option></select></label>{period === '日' ? <label>统计日期<input type="date" value={date} onChange={e => setDate(e.target.value)}/></label> : <label>统计月份<input type="month" value={month} onChange={e => setMonth(e.target.value)}/></label>}<PointSelect all value={point} onChange={value => { setPoint(value); setContext(''); }}/></> : <><RangeFields from={from} to={to} setFrom={setFrom} setTo={setTo}/><label>装置或关键字<span className="hr-search"><MagnifyingGlass size={17}/><input value={query} onChange={e => setQuery(e.target.value)} placeholder="全部示例数据"/></span></label></>}<button className="oc-primary hr-submit" type="submit"><FileText size={16}/>生成报表</button></div>{error && <p className="hr-error" role="alert">{error}</p>}</form>
    <div className="oc-list-head hr-result-heading"><div><h2>报表结果</h2>{result && <span>{result.type} · 共 {result.rows.length} 条</span>}</div>{result && <div className="hr-actions"><button className="oc-button" onClick={() => setNotice('演示操作：未连接后端，不会导出文件。')}><FileArrowDown size={16}/>导出 Excel</button><button className="oc-button" onClick={() => setNotice('演示操作：未连接后端，不会打印报表。')}><Printer size={16}/>打印</button></div>}</div>
    {notice && <div className="hr-notice" role="status">{notice}</div>}
    {result ? <><div className="hr-result-note">生成条件：{result.conditions} · 示例结果</div><div className="oc-table-wrap"><table className="oc-table hr-table"><thead><tr>{result.heads.map(h => <th key={h}>{h}</th>)}</tr></thead><tbody>{result.rows.map((row, i) => <tr key={i}>{row.map((cell, j) => <td key={j}>{cell}</td>)}</tr>)}</tbody></table>{!result.rows.length && <div className="oc-empty">没有匹配的示例记录，请调整生成条件</div>}</div></> : <div className="hr-placeholder"><FileText size={28}/><strong>选择条件后生成报表</strong><span>这里将显示模拟结果</span></div>}
  </div>;
}
