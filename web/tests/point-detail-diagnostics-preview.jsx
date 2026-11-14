// Isolated production UI: no requests reach an engineering or device service.
import React, {useState} from 'react';
import {createRoot} from 'react-dom/client';
import {PointDetailsContent} from '../features/data/PointDetailsContent.jsx';
import '../features/data/data.css';
import '../features/diagnostics/workspace.css';
import '../app/app-shell.css';
import '../app/management-theme.css';
import '../app/central-theme.css';
import '../app/central-unified.css';
import '../shared/ui/controls.css';

const channels=[{channelId:'channel-000',name:'进线采集'},{channelId:'channel-001',name:'备用采集'}];
const points=Array.from({length:2},(_,index)=>({pointId:`point-${index}`,name:index?'备用开关':'进线开关',unit:'',valueKind:'single_point',metadataRevisionId:'published',sourceStatus:'active',sources:[{nodeId:'node',channelId:`channel-00${index}`,bindingId:`binding-${index}`,enabled:true}]}));
let mode = 'normal', log = () => {};
const respond = (body, status = 200) => new Response(JSON.stringify(body), {status, headers: {'Content-Type': 'application/json'}});
globalThis.fetch = async (input, options = {}) => {
  const url = new URL(input, location.href), fields = Object.fromEntries(url.searchParams);
  log(`${options.method || 'GET'} ${url.pathname} ${JSON.stringify(fields)}`);
  if (options.method && options.method !== 'GET') return respond({message: 'fixture denies writes'}, 405);
  if (mode === 'expired') return respond({message: '会话已失效'}, 401);
  if (url.pathname === '/api/v1/diagnostics/point') {
    const point = points.find(point => point.pointId === fields.pointId);
    if (!point) return respond({message: '没有读取权限'}, 403);
    if (mode === 'query-error') return respond({message:'没有诊断读取权限'},403);
    if (mode === 'late-query') await new Promise(resolve => setTimeout(resolve, 10000));
    const sources = point.sources.map(source => ({...source, channelName: channels.find(channel => channel.channelId === source.channelId).name}));
    const quality = {validity: mode === 'bad-quality' ? 'bad' : 'good', freshness:'fresh', test:mode === 'bad-quality', substituted:false, raw:{protocol:'iec104',bits:'0'}};
    const observation = {pointId:point.pointId,bindingId:point.sources[0]?.bindingId,channelId:point.sources[0]?.channelId,sourceGeneration:'1',quality,sourceTime:null,receivedTime:{seconds:'1794612073',nanos:123456789}};
    const snapshot = {configRevision:'published',instanceId:'instance',streamId:'stream',snapshotId:'snapshot',sessionEpoch:'1',nextSequence:'18446744073709551615',availability:'current',expectedSourceGeneration:'1',point:observation};
    const report = {schemaVersion:1,projectId:'project',pointId:point.pointId,published:{revisionId:'published',name:point.name,unit:point.unit,valueKind:point.valueKind,sourceStatus:sources.length?'enabled':'missing',sources},availability:sources.length?'current':'no_observation',runtime:sources.length?{nodeId:'node',nodeOnline:true,projectRegistered:true,expectedRevision:'published',reportedRevision:'published',authenticatedSessionEpoch:'1',snapshot}:null,issues:[]};
    if (mode === 'stale-version') {report.availability='stale';report.runtime.reportedRevision='previous';snapshot.configRevision='previous';snapshot.availability='stale';report.issues=['reported_revision_mismatch','snapshot_revision_mismatch','stale_observation'];}
    if (mode === 'missing-snapshot') {report.availability='awaiting_sync';report.runtime.snapshot=null;report.issues=['awaiting_sync'];}
    if (mode === 'source-conflict') {report.published.sources.push({...sources[0],bindingId:'conflicting'});report.published.sourceStatus='ambiguous';report.availability='no_observation';report.runtime=null;report.issues=['ambiguous_source'];}
    if (mode === 'replaced') {report.published.revisionId='next-published';report.availability='stale';}
    return respond(report);
  }
  return respond({message: 'fixture missing route'}, 404);
};
function Preview() {
  const [epoch,setEpoch]=useState(1),[business,setBusiness]=useState('forward'),[events,setEvents]=useState([]),[expired,setExpired]=useState(false),[zoom,setZoom]=useState('1'),[index,setIndex]=useState(0),[open,setOpen]=useState(true),[allowed,setAllowed]=useState(true),[preview,setPreview]=useState(false);
  log=value=>setEvents(previous=>[...previous,value]);
  const point=points[index];
  return <div className="pc-app-shell" data-business={business} style={{display:'block',minHeight:'100vh',zoom:Number(zoom)}}>
    <div style={{padding:12,display:'flex',flexWrap:'wrap',gap:12,maxWidth:800}}>
      <label>验证业务 <select aria-label="验证业务" value={business} onChange={event=>setBusiness(event.target.value)}>{['forward','auxiliary','central'].map(value=><option key={value}>{value}</option>)}</select></label>
      <label>验证缩放 <select aria-label="验证缩放" value={zoom} onChange={event=>setZoom(event.target.value)}><option value="1">100%</option><option value="2">200%</option></select></label>
      <label>验证点位 <select aria-label="验证点位" value={index} onChange={event=>setIndex(Number(event.target.value))}>{points.map((point,index)=><option key={point.pointId} value={index}>{point.name}</option>)}</select></label>
      <label>验证场景 <select aria-label="验证场景" onChange={event=>{mode=event.target.value;}}>{['normal','expired','bad-quality','stale-version','missing-snapshot','source-conflict','query-error','late-query','replaced'].map(value=><option key={value}>{value}</option>)}</select></label>
      <label><input type="checkbox" checked={allowed} onChange={event=>setAllowed(event.target.checked)}/>诊断模块</label>
      <label><input type="checkbox" checked={preview} onChange={event=>setPreview(event.target.checked)}/>草稿预览</label>
      <button type="button" onClick={()=>setOpen(true)}>打开详情</button><button type="button" onClick={()=>{setEvents([]);setEpoch(value=>value+1);setExpired(false);}}>重置验证</button>
    </div>
    <main className="pc-data-app" style={{margin:24,padding:16}}><p>模拟原点表，第37页；关闭详情仍保留筛选与页码。</p>
      {open&&<aside className="pc-data-detail-drawer" role="dialog" aria-label="点位详情侧栏"><PointDetailsContent key={`${epoch}:${point.pointId}`} point={point} projectId="project" revisionId="published" context={{business,visible:true,epoch,canDiagnose:allowed,preview,onSessionExpired(){setExpired(true);}}} onClose={()=>setOpen(false)}><dl className="pc-data-detail-values"><dt>原始值</dt><dd>1</dd><dt>数据质量</dt><dd>良好</dd></dl><details><summary>高级信息与稳定 ID</summary><p>{point.pointId}</p></details></PointDetailsContent></aside>}
    </main>
    {expired&&<output>会话失效回调已触发</output>}
    <details style={{margin:24,maxWidth:780}}><summary>隔离请求记录</summary><pre aria-label="诊断请求记录" style={{whiteSpace:'pre-wrap',overflowWrap:'anywhere'}}>{events.join('\n')}</pre></details>
  </div>;
}
createRoot(document.getElementById('root')).render(<Preview/>);
