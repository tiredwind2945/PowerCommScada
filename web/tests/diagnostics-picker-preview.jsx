// Isolated production UI: no requests reach an engineering or device service.
import React, {useState} from 'react';
import {createRoot} from 'react-dom/client';
import {PointDiagnostics} from '../features/diagnostics/PointDiagnostics.jsx';
import '../features/diagnostics/workspace.css';
import '../app/app-shell.css';
import '../app/management-theme.css';
import '../app/central-theme.css';
import '../app/central-unified.css';
import '../shared/ui/controls.css';

const channelKey = id => btoa(JSON.stringify(['node', id])).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
const channels = Array.from({length: 103}, (_, index) => ({channelKey: channelKey(`channel-${String(index).padStart(3, '0')}`), channelId: `channel-${String(index).padStart(3, '0')}`, nodeId: 'node', name: index < 2 ? `采集通道${index === 0 ? '甲' : '乙'}` : `备用通道${index}`, archived: false})).sort((a,b) => a.channelKey < b.channelKey ? -1 : 1);
const points = Array.from({length: 10003}, (_, index) => ({pointId: `point-${String(index).padStart(5, '0')}`, name: index < 2 || index === 6 ? '同名点' : index === 9996 ? '超长名称_主变高压侧电压_' + '变电站一号母线'.repeat(12) : `诊断点${String(index).padStart(5, '0')}`, unit: '', valueKind: index % 3 === 0 ? 'analog' : index % 3 === 1 ? 'single_point' : 'double_point', metadataRevisionId: 'published', metadataUnavailable: false, sourceStatus: index === 10002 ? 'unbound' : 'active', canReadRealtime: true, canReadHistory: false, historySources: [], sources: index === 10002 ? [] : [{nodeId: 'node', channelId: index % 2 ? 'channel-001' : 'channel-000', bindingId: `binding-${index}`, enabled: true}]}));
let mode = 'normal', log = () => {};
const respond = (body, status = 200) => new Response(JSON.stringify(body), {status, headers: {'Content-Type': 'application/json'}});
globalThis.fetch = async (input, options = {}) => {
  const url = new URL(input, location.href), fields = Object.fromEntries(url.searchParams);
  log(`${options.method || 'GET'} ${url.pathname} ${JSON.stringify(fields)}`);
  if (options.method && options.method !== 'GET') return respond({message: 'fixture denies writes'}, 405);
  if (mode === 'expired') return respond({message: '会话已失效'}, 401);
  const base = {schemaVersion: 1, purpose: 'realtime', projectId: 'project', activeRevisionId: 'published'};
  if (url.pathname.endsWith('/channels')) {
    if (mode === 'channel-error') return respond({message: '通道读取失败'}, 503);
    const list = channels.filter(channel => !fields.afterChannelKey || channel.channelKey > fields.afterChannelKey), rows = list.slice(0, Number(fields.limit));
    return respond({...base, channels: rows, nextAfterChannelKey: list.length > rows.length ? rows.at(-1).channelKey : null});
  }
  if (url.pathname.endsWith('/points')) {
    if (mode === 'point-error') return respond({message: '点位读取失败'}, 503);
    if (mode === 'conflict') return respond({message: '版本已变化'}, 409);
    if (mode === 'slow' && fields.channelKey === channelKey('channel-000')) await new Promise(resolve => setTimeout(resolve, 900));
    let list = points.filter(point => (!fields.channelKey || point.sources.some(source => channelKey(source.channelId) === fields.channelKey)) && (!fields.q || point.name.includes(fields.q)) && (!fields.pointKind || fields.pointKind === (['single_point', 'double_point'].includes(point.valueKind) ? 'signal' : point.valueKind === 'analog' ? 'measurement' : 'other')));
    if (fields.order === 'source') list.sort((a, b) => (a.sources[0]?.channelId || '~').localeCompare(b.sources[0]?.channelId || '~') || a.pointId.localeCompare(b.pointId));
    if (fields.afterPointId) {const cursor = list.findIndex(point => point.pointId === fields.afterPointId);if (cursor < 0) return respond({message:'游标不在当前范围'},409);list = list.slice(cursor + 1);}
    const rows = list.slice(0, Number(fields.limit));
    return respond({...base, points: rows, nextAfterPointId: list.length > rows.length ? rows.at(-1).pointId : null});
  }
  if (url.pathname === '/api/v1/diagnostics/point') {
    const point = points.find(point => point.pointId === fields.pointId);
    if (!point) return respond({message: '没有读取权限'}, 403);
    if (mode === 'query-error') return respond({message:'没有诊断读取权限'},403);
    if (mode === 'late-query') await new Promise(resolve => setTimeout(resolve, 1000));
    const sources = point.sources.map(source => ({...source, channelName: channels.find(channel => channel.channelId === source.channelId).name}));
    const quality = {validity: mode === 'bad-quality' ? 'bad' : 'good', freshness:'fresh', test:mode === 'bad-quality', substituted:false, raw:{protocol:'iec104',bits:'0'}};
    const observation = {pointId:point.pointId,bindingId:point.sources[0]?.bindingId,channelId:point.sources[0]?.channelId,sourceGeneration:'1',quality,sourceTime:null,receivedTime:{seconds:'1794612073',nanos:123456789}};
    const snapshot = {configRevision:'published',instanceId:'instance',streamId:'stream',snapshotId:'snapshot',sessionEpoch:'1',nextSequence:'18446744073709551615',availability:'current',expectedSourceGeneration:'1',point:observation};
    const report = {schemaVersion:1,projectId:'project',pointId:point.pointId,published:{revisionId:'published',name:point.name,unit:point.unit,valueKind:point.valueKind,sourceStatus:sources.length?'enabled':'missing',sources},availability:sources.length?'current':'no_observation',runtime:sources.length?{nodeId:'node',nodeOnline:true,projectRegistered:true,expectedRevision:'published',reportedRevision:'published',authenticatedSessionEpoch:'1',snapshot}:null,issues:[]};
    if (mode === 'stale-version') {report.availability='stale';report.runtime.reportedRevision='previous';snapshot.configRevision='previous';snapshot.availability='stale';report.issues=['reported_revision_mismatch','snapshot_revision_mismatch','stale_observation'];}
    if (mode === 'missing-snapshot') {report.availability='awaiting_sync';report.runtime.snapshot=null;report.issues=['awaiting_sync'];}
    if (mode === 'source-conflict') {report.published.sources.push({...sources[0],bindingId:'conflicting'});report.published.sourceStatus='ambiguous';report.availability='no_observation';report.runtime=null;report.issues=['ambiguous_source'];}
    return respond(report);
  }
  return respond({message: 'fixture missing route'}, 404);
};
function Preview() {
  const [epoch, setEpoch] = useState(1), [business, setBusiness] = useState('forward'), [events, setEvents] = useState([]), [expired, setExpired] = useState(false);
  log = value => setEvents(previous => [...previous, value]);
  return <div className="pc-app-shell" data-business={business} style={{display: 'block', minHeight: '100vh'}}>
    <div style={{padding: 12, display: 'flex', flexWrap: 'wrap', gap: 12}}>
      <label>验证业务 <select aria-label="验证业务" value={business} onChange={event => setBusiness(event.target.value)}>{['forward', 'auxiliary', 'central'].map(value => <option key={value}>{value}</option>)}</select></label>
      <label>验证场景 <select aria-label="验证场景" onChange={event => {mode = event.target.value;}}>{['normal', 'channel-error', 'point-error', 'conflict', 'expired', 'slow', 'bad-quality', 'stale-version', 'missing-snapshot', 'source-conflict', 'query-error', 'late-query'].map(value => <option key={value}>{value}</option>)}</select></label>
      <button type="button" onClick={() => {setEvents([]);setEpoch(value => value + 1);setExpired(false);}}>重置选择器</button>
    </div>
    <main style={{padding: 24}}><div className="pc-maintenance"><PointDiagnostics key={epoch} context={{projectId: 'project', activeRevisionId: 'published', visible: true, epoch, onSessionExpired() {setExpired(true);}}}/></div></main>
    {expired && <output>会话失效回调已触发</output>}
    <details style={{margin: 24}}><summary>隔离请求记录</summary><pre aria-label="目录请求记录" style={{whiteSpace:'pre-wrap',overflowWrap:'anywhere'}}>{events.join('\n')}</pre></details>
  </div>;
}
createRoot(document.getElementById('root')).render(<Preview/>);
