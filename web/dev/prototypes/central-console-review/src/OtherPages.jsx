import React, { useEffect, useLayoutEffect, useMemo, useRef, useState } from 'react';
import { CaretDown, CaretRight, Check, FileText, MagnifyingGlass, PencilSimple, Plus, Trash, X } from '@phosphor-icons/react';
import './OtherPages.css';

const sources = ['1# 主变保护装置', '2# 进线测控装置', '3# 母线测控装置'];
const pointNames = ['A 相电压', 'B 相电压', 'C 相电压', 'A 相电流', 'B 相电流', 'C 相电流', '有功功率', '无功功率', '功率因数', '频率', '开关位置', '保护动作'];
export const points = sources.flatMap((source, si) => pointNames.map((name, pi) => ({
  id: `${si + 1}-${pi + 1}`, source, name: `${si + 1}# ${name}`,
  type: pi >= 10 ? '遥信' : '遥测', address: pi >= 10 ? String(pi - 9) : String(16385 + pi),
  value: pi >= 10 ? (pi === 10 ? '合位' : '正常') : [110.2, 109.8, 110.1, 125.4, 124.9, 125.1, 23.6, 4.8, 0.98, 50.0][pi].toFixed(pi === 8 ? 2 : 1),
  unit: pi >= 10 ? '—' : ['kV', 'kV', 'kV', 'A', 'A', 'A', 'MW', 'Mvar', '—', 'Hz'][pi],
  quality: '正常',
}))); 
const initialTargets = [
  { id: 1, name: '集控中心上送', protocol: 'IEC 104', address: '0.0.0.0', port: '2404', ca: '1', selected: points.slice(0, 8).map(p => p.id) },
  { id: 2, name: '调度数据上送', protocol: 'UDP', address: '192.168.10.100', port: '9000', ca: '1', selected: points.slice(12, 18).map(p => p.id) },
];

export function ForwardingPage() {
  const [targets, setTargets] = useState(initialTargets);
  const [open, setOpen] = useState(1);
  const [selecting, setSelecting] = useState(null);
  const [query, setQuery] = useState('');
  const [source, setSource] = useState('全部装置');
  const selectedTarget = targets.find(t => t.id === selecting);
  const shownPoints = points.filter(p => (source === '全部装置' || p.source === source) && `${p.name}${p.address}`.toLowerCase().includes(query.toLowerCase()));
  const patch = (id, next) => setTargets(items => items.map(t => t.id === id ? { ...t, ...next } : t));
  const togglePoint = id => patch(selecting, { selected: selectedTarget.selected.includes(id) ? selectedTarget.selected.filter(x => x !== id) : [...selectedTarget.selected, id] });
  const allShown = shownPoints.length > 0 && shownPoints.every(p => selectedTarget?.selected.includes(p.id));
  const toggleShown = () => {
    const ids = shownPoints.map(p => p.id);
    patch(selecting, { selected: allShown ? selectedTarget.selected.filter(id => !ids.includes(id)) : [...new Set([...selectedTarget.selected, ...ids])] });
  };
  const add = () => {
    const id = Date.now();
    setTargets(items => [...items, { id, name: `新转发目标 ${items.length + 1}`, protocol: 'IEC 104', address: '0.0.0.0', port: '2404', ca: '1', selected: [] }]);
    setOpen(id);
  };
  return <div className="oc-page">
    <div className="oc-heading"><div><h1>转发配置</h1><p>选择采集点，配置数据的转发目标</p></div><span className="oc-demo">演示数据</span></div>
    <div className="oc-table-wrap"><table className="oc-table oc-target-table"><thead><tr><th aria-label="展开"></th><th>目标名称</th><th>转发协议</th><th>目标地址</th><th>转发点数</th><th>配置状态</th><th>操作</th></tr></thead><tbody>
      {targets.map(t => <React.Fragment key={t.id}><tr className={open === t.id ? 'oc-active-row' : ''}>
        <td><button className="oc-icon-btn" aria-label={`${open === t.id ? '收起' : '展开'}${t.name}`} onClick={() => setOpen(open === t.id ? null : t.id)}>{open === t.id ? <CaretDown size={17}/> : <CaretRight size={17}/>}</button></td>
        <td className="oc-strong">{t.name}</td><td>{t.protocol}</td><td>{t.address}:{t.port}</td><td>{t.selected.length} 点</td><td><span className={t.selected.length ? 'oc-badge' : 'oc-badge oc-badge-muted'}>{t.selected.length ? '已配置' : '待配置'}</span></td><td><button className="oc-text-button" onClick={() => setOpen(t.id)}><PencilSimple size={17}/>编辑</button></td>
      </tr>{open === t.id && <tr><td colSpan="7" className="oc-expanded"><div className="oc-edit-grid">
        <label>目标名称<input value={t.name} onChange={e => patch(t.id, { name: e.target.value })}/></label>
        <label>转发协议<select value={t.protocol} onChange={e => patch(t.id, { protocol: e.target.value, address: e.target.value === 'IEC 104' ? '0.0.0.0' : '192.168.10.100', port: e.target.value === 'IEC 104' ? '2404' : '9000' })}><option>IEC 104</option><option>UDP</option></select></label>
        <label>{t.protocol === 'IEC 104' ? '监听 IP' : '远端 IP'}<input value={t.address} onChange={e => patch(t.id, { address: e.target.value })}/></label>
        <label>{t.protocol === 'IEC 104' ? '监听端口' : '远端端口'}<input value={t.port} inputMode="numeric" onChange={e => patch(t.id, { port: e.target.value })}/></label>
        {t.protocol === 'IEC 104' && <label>公共地址 CA<input value={t.ca} inputMode="numeric" onChange={e => patch(t.id, { ca: e.target.value })}/></label>}
      </div><div className="oc-edit-footer"><div><FileText size={19}/><span>已选择 <strong>{t.selected.length}</strong> 个采集点</span><button className="oc-button" onClick={() => { setQuery(''); setSource('全部装置'); setSelecting(t.id); }}>选择点位</button></div><button className="oc-text-button oc-danger" onClick={() => { setTargets(items => items.filter(item => item.id !== t.id)); setOpen(null); }}><Trash size={16}/>移除目标</button></div></td></tr>}</React.Fragment>)}
    </tbody></table>{!targets.length && <div className="oc-empty">还没有转发目标，添加后选择需要转发的采集点。</div>}</div>
    <button className="oc-add" onClick={add}><Plus size={18}/>添加转发目标</button>
    {selectedTarget && <div className="oc-overlay" role="presentation" onMouseDown={e => { if (e.target === e.currentTarget) setSelecting(null); }}><section className="oc-dialog" role="dialog" aria-modal="true" aria-labelledby="oc-points-title"><header><div><h2 id="oc-points-title">选择转发点</h2><p>{selectedTarget.name} · 已选 {selectedTarget.selected.length} 点</p></div><button className="oc-icon-btn" aria-label="关闭" onClick={() => setSelecting(null)}><X size={20}/></button></header><div className="oc-filters"><label className="oc-search"><MagnifyingGlass size={17}/><input placeholder="搜索点名或地址" value={query} onChange={e => setQuery(e.target.value)}/></label><select aria-label="筛选采集装置" value={source} onChange={e => setSource(e.target.value)}><option>全部装置</option>{sources.map(s => <option key={s}>{s}</option>)}</select><button className="oc-button" onClick={toggleShown}>{allShown ? '取消当前结果' : '选择当前结果'}</button></div><div className="oc-dialog-table"><table className="oc-table"><thead><tr><th>选择</th><th>点位名称</th><th>采集装置</th><th>类型</th><th>地址</th></tr></thead><tbody>{shownPoints.map(p => <tr key={p.id}><td><input type="checkbox" aria-label={`选择 ${p.name}`} checked={selectedTarget.selected.includes(p.id)} onChange={() => togglePoint(p.id)}/></td><td>{p.name}</td><td>{p.source}</td><td>{p.type}</td><td>{p.address}</td></tr>)}</tbody></table>{!shownPoints.length && <div className="oc-empty">没有找到匹配的点位</div>}</div><footer><span>选择仅包含当前已有采集点</span><button className="oc-primary" onClick={() => setSelecting(null)}><Check size={16}/>完成</button></footer></section></div>}
  </div>;
}

export function RealtimePage({ scenario = 'example', published = true, channels = [] }) {
  const showExample = scenario === 'example' && published;
  const [query, setQuery] = useState('');
  const [source, setSource] = useState('全部装置');
  const [type, setType] = useState('全部类型');
  const [page, setPage] = useState(1);
  const [pageSizeMode, setPageSizeMode] = useState('auto');
  const [autoPageSize, setAutoPageSize] = useState(10);
  const [overviewExpanded, setOverviewExpanded] = useState(true);
  const tableWrapRef = useRef(null);
  const overviewRef = useRef(null);
  const listHeadRef = useRef(null);
  const paginationRef = useRef(null);
  const measuredAutoSize = useRef(10);
  const rowHeight = useRef(68);
  const pageSize = pageSizeMode === 'auto' ? autoPageSize : Number(pageSizeMode);
  const [jumpPage, setJumpPage] = useState('');
  const [jumpError, setJumpError] = useState('');
  const overview = useMemo(() => ({
    devices: new Set(points.map(p => p.source)).size,
    total: points.length,
    telemetry: points.filter(p => p.type === '遥测').length,
    signals: points.filter(p => p.type === '遥信').length,
    normal: points.filter(p => p.quality === '正常').length,
    abnormal: points.filter(p => p.quality !== '正常').length,
  }), []);
  const filtered = useMemo(() => points.filter(p => (source === '全部装置' || p.source === source) && (type === '全部类型' || p.type === type) && `${p.name}${p.address}`.toLowerCase().includes(query.toLowerCase())), [query, source, type]);
  const pages = Math.ceil(filtered.length / pageSize);
  const current = pages ? Math.min(page, pages) : 0;
  useLayoutEffect(() => {
    const tableWrap = tableWrapRef.current;
    const pagination = paginationRef.current;
    if (!tableWrap || !pagination) return;
    let frame = 0;
    const measure = () => {
      if (!tableWrap.getClientRects().length) return;
      const table = tableWrap.querySelector('table');
      const header = table?.tHead;
      const row = table?.tBodies[0]?.rows[0];
      if (row?.getBoundingClientRect().height) rowHeight.current = row.getBoundingClientRect().height;
      // Use document coordinates so ordinary scrolling does not change the page size.
      const tableTop = tableWrap.getBoundingClientRect().top + window.scrollY;
      const paginationStyle = getComputedStyle(pagination);
      const paginationSpace = pagination.getBoundingClientRect().height + parseFloat(paginationStyle.marginTop || '0');
      const headerHeight = header?.getBoundingClientRect().height || 58;
      const horizontalScrollbar = Math.max(0, tableWrap.offsetHeight - tableWrap.clientHeight - 2);
      const room = window.innerHeight - tableTop - headerHeight - paginationSpace - horizontalScrollbar - 24;
      const nextSize = Math.min(100, Math.max(1, Math.floor(room / rowHeight.current)));
      if (nextSize !== measuredAutoSize.current) {
        const previousSize = measuredAutoSize.current;
        measuredAutoSize.current = nextSize;
        if (pageSizeMode === 'auto') {
          setPage(previous => {
            const oldLastPage = Math.max(1, Math.ceil(filtered.length / previousSize));
            const newLastPage = Math.max(1, Math.ceil(filtered.length / nextSize));
            return Math.min(newLastPage, Math.floor(((Math.min(previous, oldLastPage) - 1) * previousSize) / nextSize) + 1);
          });
          setJumpError('');
        }
        setAutoPageSize(nextSize);
      }
    };
    const schedule = () => { cancelAnimationFrame(frame); frame = requestAnimationFrame(measure); };
    const observer = new ResizeObserver(schedule);
    [overviewRef.current, listHeadRef.current, tableWrap.querySelector('thead'), pagination].filter(Boolean).forEach(element => observer.observe(element));
    window.addEventListener('resize', schedule);
    schedule();
    return () => { cancelAnimationFrame(frame); observer.disconnect(); window.removeEventListener('resize', schedule); };
  }, [pageSizeMode, filtered.length, showExample]);
  useEffect(() => {
    const navigate = event => {
      if (event.detail?.page !== '实时点位') return;
      const point = typeof event.detail.point === 'string' ? event.detail.point : event.detail.point?.name;
      const device = typeof event.detail.device === 'string' ? event.detail.device : event.detail.device?.name;
      setQuery(point || '');
      setSource(sources.includes(device) ? device : '全部装置');
      setType('全部类型'); setPage(1); setJumpPage(''); setJumpError('');
    };
    window.addEventListener('prototype-navigate', navigate);
    return () => window.removeEventListener('prototype-navigate', navigate);
  }, []);
  const resetPagination = () => { setPage(1); setJumpPage(''); setJumpError(''); };
  const changePage = next => { setPage(next); setJumpPage(''); setJumpError(''); };
  const handleJump = e => {
    e.preventDefault();
    const requested = Number(jumpPage);
    if (!/^[0-9]+$/.test(jumpPage) || !Number.isSafeInteger(requested) || requested < 1 || requested > pages) {
      setJumpError(`请输入 1 到 ${pages} 的整数`);
      return;
    }
    changePage(requested);
  };
  if (!showExample) return <div className="oc-page oc-realtime-page"><h1>实时点位</h1><section className="point-empty-card"><h2>{published ? '模拟发布已完成' : '还没有可查看的点位'}</h2><p>{published ? '此原型不会连接设备或解析点表，因此不会产生真实采集数据。可切换到示例工程体验点位、接线图和报表。' : channels.length ? '先完成采集资料并模拟发布，再查看数据。原型不连接现场设备。' : '先添加采集通道并发布，才能查看实时点位。'}</p><div><button className="oc-primary" onClick={() => window.dispatchEvent(new CustomEvent('prototype-navigate', {detail:{page:'采集配置'}}))}>前往采集配置</button><button className="oc-button" onClick={() => window.dispatchEvent(new CustomEvent('prototype-set-scenario', {detail:{scenario:'example'}}))}>体验示例工程</button></div></section></div>;
  return <div className="oc-page oc-realtime-page">
    <section ref={overviewRef} className="oc-realtime-overview" aria-label="点位总览">
      <h1>实时点位</h1><div className="oc-overview-heading"><div><h2><button type="button" className="oc-overview-toggle" aria-expanded={overviewExpanded} aria-controls="oc-realtime-summary" onClick={() => setOverviewExpanded(expanded => !expanded)}>总览 {overviewExpanded ? <CaretDown size={16} aria-hidden="true"/> : <CaretRight size={16} aria-hidden="true"/>}</button></h2><span>全部点位，不随筛选变化</span></div><span className="oc-demo">演示数据</span></div>
      <div id="oc-realtime-summary" className="oc-summary" hidden={!overviewExpanded}><div><span>采集装置</span><strong>{overview.devices} <small>个</small></strong></div><div><span>点位总数</span><strong>{overview.total} <small>点</small></strong></div><div><span>遥测</span><strong>{overview.telemetry} <small>点</small></strong></div><div><span>遥信</span><strong>{overview.signals} <small>点</small></strong></div><div><span>质量正常</span><strong>{overview.normal} <small>点</small></strong></div><div><span>质量异常</span><strong>{overview.abnormal} <small>点</small></strong></div></div>
    </section>
    <div ref={listHeadRef} className="oc-list-head"><div><h2>点位列表</h2><span>共 {filtered.length} 点</span></div><div className="oc-filters"><label className="oc-search"><MagnifyingGlass size={17}/><input aria-label="搜索点名或地址" placeholder="搜索点名或地址" value={query} onChange={e => { setQuery(e.target.value); resetPagination(); }}/></label><select aria-label="筛选采集装置" value={source} onChange={e => { setSource(e.target.value); resetPagination(); }}><option>全部装置</option>{sources.map(s => <option key={s}>{s}</option>)}</select><select aria-label="筛选点位类型" value={type} onChange={e => { setType(e.target.value); resetPagination(); }}><option>全部类型</option><option>遥测</option><option>遥信</option></select></div></div>
    <div ref={tableWrapRef} className="oc-table-wrap"><table className="oc-table oc-realtime-table"><thead><tr><th>序号</th><th>点位名称</th><th>采集装置</th><th>类型</th><th>地址</th><th>当前值</th><th>单位</th><th>质量</th><th>接收时间</th><th>操作</th></tr></thead><tbody>{filtered.slice((current - 1) * pageSize, current * pageSize).map((p, i) => <tr key={p.id}><td>{(current - 1) * pageSize + i + 1}</td><td className="oc-strong">{p.name}</td><td>{p.source}</td><td>{p.type}</td><td>{p.address}</td><td className="oc-strong">{p.value}</td><td>{p.unit}</td><td><span className="oc-quality">● <span>{p.quality}</span></span></td><td>2026-11-11 10:54:32</td><td><span className="point-row-actions"><button className="oc-text-button" onClick={() => window.dispatchEvent(new CustomEvent('prototype-navigate', {detail:{page:'历史数据', point:p.name, device:p.source}}))}>查看历史</button><button className="oc-text-button" onClick={() => window.dispatchEvent(new CustomEvent('prototype-navigate', {detail:{page:'报表', point:p.name, device:p.source}}))}>生成报表</button></span></td></tr>)}</tbody></table>{!filtered.length && <div className="oc-empty">没有找到匹配的点位</div>}</div>
    <nav ref={paginationRef} className="oc-pagination" aria-label="点位列表分页">
      <span className="oc-pagination-info" aria-live="polite">共 {filtered.length} 点 · 第 {current} / {pages} 页</span>
      <div className="oc-pagination-controls">
        <label className="oc-page-size">每页 <select className="oc-auto-page-size" aria-label="每页点数" value={pageSizeMode} onChange={e => { setPageSizeMode(e.target.value); resetPagination(); }}><option value="auto">自动（{autoPageSize} 点）</option>{[10, 20, 50, 100].map(size => <option key={size} value={size}>{size} 点</option>)}</select></label>
        <button className="oc-button" disabled={current <= 1} onClick={() => changePage(current - 1)}>上一页</button>
        <button className="oc-button" disabled={!pages || current === pages} onClick={() => changePage(current + 1)}>下一页</button>
        <form className="oc-page-jump" onSubmit={handleJump} noValidate>
          <label htmlFor="oc-realtime-jump">跳至</label>
          <input id="oc-realtime-jump" className="oc-page-jump-input" type="text" inputMode="numeric" value={jumpPage} onChange={e => { setJumpPage(e.target.value); setJumpError(''); }} disabled={!pages} aria-invalid={Boolean(jumpError)} aria-describedby={jumpError ? 'oc-realtime-jump-error' : undefined}/>
          <span>页</span><button className="oc-button" type="submit" disabled={!pages}>跳转</button>
          {jumpError && <span id="oc-realtime-jump-error" className="oc-page-jump-error" role="alert">{jumpError}</span>}
        </form>
      </div>
    </nav>
  </div>;
}
