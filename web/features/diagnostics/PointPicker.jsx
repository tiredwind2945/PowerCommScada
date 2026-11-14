import React, {useEffect, useId, useMemo, useRef, useState} from 'react';
import {createDataClient} from '../data/client.mjs';
import {channelDisplayName} from '../data/directory-labels.mjs';
import {channelKeyFor} from '../data/model.mjs';
import {kindLabel} from './presentation.mjs';
import {DiagnosticIdentity} from './DiagnosticIdentity.jsx';
import '../../shared/ui/controls.css';

const PAGE_SIZE = 50;
export function PointPicker({projectId, revisionId, pointId, pointName, onPoint, onSessionExpired}) {
  const client = useMemo(() => createDataClient(), []);
  const [channels, setChannels] = useState({items: [], busy: true, error: null});
  const [channelReload, setChannelReload] = useState(0);
  const [filter, setFilter] = useState({channelKey: '', search: '', pointKind: '', cursors: [''], page: 0, reload: 0});
  const [expanded, setExpanded] = useState(!pointId);
  const candidateId = useId(), trigger = useRef(null);
  const [result, setResult] = useState(null);
  const {channelKey, search, pointKind, cursors, page, reload} = filter;
  const requestKey = JSON.stringify([projectId, revisionId, channelKey, search, pointKind, cursors[page], reload]);
  const current = result?.key === requestKey ? result : null;
  const busy = !!projectId && (!current || current.busy);
  const points = current?.points || [];
  const channelNames = new Map(channels.items.map((channel, index) => [channel.channelKey, channelDisplayName(channel, index, channels.items.length)]));

  useEffect(() => {
    const controller = new AbortController();
    setChannels({items: [], busy: !!projectId, error: null});
    if (projectId) void (async () => {
      const items = [], seen = new Set();
      let afterChannelKey = '', baseline = revisionId;
      do {
        const body = await client.channels({projectId, expectedActiveRevisionId: baseline, limit: 100, afterChannelKey}, controller.signal);
        if (controller.signal.aborted) return;
        baseline ||= body.activeRevisionId;
        for (const channel of body.channels) {
          if (seen.has(channel.channelKey)) throw new Error('通道目录已变化，请重新读取。');
          seen.add(channel.channelKey);items.push(channel);
        }
        if (items.length > 1000 || items.length === 1000 && body.nextAfterChannelKey) throw new Error('通道超过选择器预算，可使用点名搜索。');
        afterChannelKey = body.nextAfterChannelKey;
      } while (afterChannelKey);
      setChannels({items, busy: false, error: null});
    })().catch(error => {
      if (controller.signal.aborted) return;
      setChannels({items: [], busy: false, error});
      if (error.status === 401) onSessionExpired?.();
    });
    return () => controller.abort();
  }, [client, projectId, revisionId, channelReload]);

  useEffect(() => {
    if (!projectId) return;
    const controller = new AbortController();
    const timer = setTimeout(() => {
      client.points({projectId, expectedActiveRevisionId: revisionId, channelKey, q: search.trim(), pointKind, order: 'source', limit: PAGE_SIZE, afterPointId: cursors[page]}, controller.signal).then(body => {
        if (!controller.signal.aborted) setResult({key: requestKey, points: body.points, next: body.nextAfterPointId, busy: false});
      }).catch(error => {
        if (controller.signal.aborted) return;
        setResult({key: requestKey, points: [], error, busy: false});
        if (error.status === 401) onSessionExpired?.();
      });
    }, 250);
    return () => {clearTimeout(timer);controller.abort();};
  }, [client, requestKey]);

  useEffect(() => {if (pointId && pointName) setExpanded(false);}, [pointId, pointName]);

  function changeFilter(change) {
    onPoint('');setResult(null);setExpanded(true);
    setFilter(previous => ({...previous, ...change, page: 0, cursors: ['']}));
  }
  function turnPage(target) {
    onPoint('');setResult(null);setExpanded(true);
    setFilter(previous => ({...previous, page: target, cursors: target > page ? [...cursors.slice(0, page + 1), current.next] : cursors}));
  }
  const channelLabel = point => [...new Set(point.sources.map(source => channelNames.get(channelKeyFor(source)) || '采集通道'))].join(' / ') || '无采集通道';
  const candidateIdentity = point => JSON.stringify([point.name, point.valueKind, channelLabel(point), point.unit]);
  const duplicates = new Map();
  for (const point of points) {const key = candidateIdentity(point);duplicates.set(key, (duplicates.get(key) || 0) + 1);}
  const selected = points.find(point => point.pointId === pointId);
  const selectedName = selected?.name || pointName || (pointId ? '当前指定点位' : '选择要核对的点位');
  function choose(point) {
    onPoint(point.pointId);setExpanded(false);trigger.current?.focus();
  }
  const message = busy ? '正在查找点位…' : current?.error
    ? current.error.status === 409 ? '工程版本已变化，请刷新页面后重新选择。' : '点位目录读取失败，可重试或按已获授权的逻辑点 ID 查询。'
    : projectId && !points.length ? '没有匹配点位，请调整通道或关键词。' : '';
  return <div className="pc-diag-picker" aria-label="诊断点位筛选">
    <div className="pc-diag-picker-fields">
      <label><span>采集通道</span><select className="pc-control" aria-label="筛选诊断通道" value={channelKey} disabled={!projectId || channels.busy || !!channels.error} onChange={event => changeFilter({channelKey: event.target.value})}>
        <option value="">{channels.busy ? '正在读取通道…' : '全部通道'}</option>{channels.items.map(channel => <option key={channel.channelKey} value={channel.channelKey}>{channelNames.get(channel.channelKey)}{channels.items.filter(item => item.name === channel.name).length > 1 ? ` · ${channel.nodeId} / ${channel.channelId}` : ''}</option>)}
      </select></label>
      <label><span>查找点位</span><input className="pc-control" type="search" aria-label="查找诊断点位" maxLength={128} value={search} placeholder="输入点名关键词" disabled={!projectId} onChange={event => changeFilter({search: event.target.value})}/></label>
      <label><span>点位类型</span><select className="pc-control" aria-label="筛选诊断点位类型" value={pointKind} disabled={!projectId} onChange={event => changeFilter({pointKind: event.target.value})}>
        <option value="">全部类型</option><option value="signal">遥信</option><option value="measurement">遥测</option><option value="other">其他</option>
      </select></label>
      <div className="pc-diag-point-field"><span>点位</span><button className="pc-control pc-diag-picker-trigger" ref={trigger} type="button" aria-label="选择诊断点位" aria-describedby={`${candidateId}-selection`} aria-expanded={expanded} aria-controls={candidateId} disabled={!projectId} onClick={() => setExpanded(value => !value)}><span id={`${candidateId}-selection`} className="pc-diag-picker-name">{selectedName}</span><span className="pc-diag-picker-toggle" aria-hidden="true">{expanded ? '收起' : '展开'}</span></button></div>
    </div>
    {channels.error && <div className="pc-diag-picker-status" role="status" data-error="true"><span>通道目录读取失败，可重试或使用点名搜索。</span><button className="pc-control pc-control--compact" type="button" onClick={() => setChannelReload(value => value + 1)}>重试通道</button></div>}
    {expanded && <div id={candidateId} className="pc-diag-candidates" tabIndex={0} aria-label="诊断候选点位滚动区域" aria-busy={busy}>
      <table aria-label="诊断候选点位"><thead><tr>{['序号', '点名', '类型', '通道', '单位'].map(label => <th key={label} scope="col">{label}</th>)}</tr></thead>
        <tbody>{points.map((point, index) => <tr key={point.pointId} data-selected={point.pointId === pointId}>
          <td>{page * PAGE_SIZE + index + 1}</td><td><div className="pc-diag-candidate-line"><button className="pc-diag-candidate-name" type="button" aria-label={`选择点位：${point.name || '未命名点位'}（第 ${page * PAGE_SIZE + index + 1} 项）`} aria-pressed={point.pointId === pointId} onClick={() => choose(point)}>{point.name || '未命名点位'}</button>{duplicates.get(candidateIdentity(point)) > 1 && <details className="pc-diag-row-identity"><summary>区分同名点</summary><DiagnosticIdentity pointId={point.pointId}/></details>}</div></td>
          <td>{kindLabel(point.valueKind)}</td><td>{channelLabel(point)}</td><td>{point.unit || '—'}</td>
        </tr>)}{!points.length && <tr><td colSpan={5}>{message || '暂无可选点位。'}</td></tr>}</tbody>
      </table>
    </div>}
    {pointId && <details className="pc-diag-selected-identity" key={pointId}><summary>所选点位标识</summary><p>{selectedName}</p><DiagnosticIdentity pointId={pointId}/></details>}
    <div className="pc-diag-picker-footer">
      <span role="status" aria-live="polite" data-error={!!current?.error}>{message || `第 ${page + 1} 页 · 本页 ${points.length} 个点位`}</span>
      <div className="pc-diag-picker-actions">
        {current?.error && <button className="pc-control pc-control--compact" type="button" onClick={() => {setResult(null);setFilter(previous => ({...previous, reload: reload + 1}));}}>重试点位</button>}
        {(search || channelKey || pointKind) && <button className="pc-control pc-control--compact" type="button" onClick={() => changeFilter({search: '', channelKey: '', pointKind: ''})}>清除筛选</button>}
        <button className="pc-control pc-control--compact" type="button" disabled={busy || !!current?.error || page === 0} onClick={() => turnPage(0)}>首页</button>
        <button className="pc-control pc-control--compact" type="button" disabled={busy || !!current?.error || page === 0} onClick={() => turnPage(page - 1)}>上一页</button>
        <button className="pc-control pc-control--compact" type="button" disabled={busy || !!current?.error || !current?.next} onClick={() => turnPage(page + 1)}>下一页</button>
      </div>
    </div>
  </div>;
}
