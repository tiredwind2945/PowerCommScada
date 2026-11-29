import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import React, {useEffect, useMemo, useRef, useState} from 'react';
import {createPublishedPageClient} from './../../features/project/published-client.mjs';
import {AcquisitionConnection} from '../../features/channels/AcquisitionConnection.jsx';
import {equipmentLocation, pointTypes} from '../../features/equipment/model.mjs';
import {auxiliaryModules,enabledModulesFor} from '../../features/auxiliary/model.mjs';
import {PointRecognitionPanel} from './../../features/point-recognition/PointRecognitionPanel.jsx';
import {PublicationVersions} from '../../features/project/PublicationProgress.jsx';
import {publicationVersions} from '../../features/project/publication-presentation.mjs';
import './published-configuration.css';

const PAGE = 16, POINT_PAGE = 32;
function Pager({page, count, size = PAGE, onChange, label}) {
  const total = Math.max(1, Math.ceil(count / size));
  return <TablePagination label={label} itemLabel="项" pageNumber={page+1} pageSize={size} totalCount={count} totalPages={total} onPage={value=>onChange((value==='last'?total:value)-1)}/>;
}
function PointPager({paging}) {
  if(!paging)return null;
  return <TablePagination label="已发布点表分页" pageNumber={paging.index+1} pageSize={50} unknownText={`本页 ${paging.count} 点 · 工程共 ${paging.total} 点`} hasNext={!!paging.nextAfterPointId} disabled={paging.busy} onPage={value=>{if(value===1)paging.first();else if(value===paging.index)paging.previous();else if(value===paging.index+2)paging.next();}}/>;
}
function ChannelConfiguration({data, paging}) {
  const [query, setQuery] = useState(''), [page, setPage] = useState(0), [selected, setSelected] = useState('');
  const [allPoints, setAllPoints] = useState(false), [pointPage, setPointPage] = useState(0);
  const matches = data.channels.filter(channel => `${channel.id} ${channel.nodeId} ${channel.protocol} ${channel.settings?.remoteAddress || ''}`.toLowerCase().includes(query.toLowerCase()));
  const shown = matches.slice(page * PAGE, (page + 1) * PAGE);
  const channel = data.channels.find(item => item.id === (paging?.filter.channelId||selected)) || shown[0];
  const showingAll = paging ? !paging.filter.channelId : allPoints;
  const points = paging ? data.points : data.points.filter(point => allPoints || point.inputs.some(input => input.channelId === channel?.id));
  return <div className="eg-published-acquisition"><aside className="eg-published-card" aria-label="已发布采集通道">
    <h2>采集通道</h2><label>查找通道<input type="search" aria-label="查找已发布通道" value={query} onChange={event => {setQuery(event.target.value);setPage(0);setPointPage(0);}} placeholder="通道、节点、协议或地址"/></label>
    {shown.map(item => <button type="button" className="eg-published-object" aria-pressed={channel?.id === item.id} key={item.id} onClick={() => {setSelected(item.id);setPointPage(0);paging?.change({channelId:item.id,equipmentId:''});}}><strong>{item.id}</strong><span>{item.protocol.toUpperCase()} · {item.enabled ? '配置启用' : '配置停用'}</span><small>节点 {item.nodeId}</small></button>)}
    {!matches.length && <p>没有匹配的通道。</p>}<Pager page={page} count={matches.length} onChange={value => {setPage(value);setPointPage(0);}} label="已发布通道分页"/>
  </aside><div className="eg-published-details"><section className="eg-published-card"><h2>连接配置</h2>{channel ? <AcquisitionConnection channel={channel} published/> : <p>选择通道查看已发布连接参数。</p>}</section>
    <section className="eg-published-card"><div className="eg-published-heading"><h2>{showingAll ? '工程逻辑点' : '本通道逻辑点'}</h2><button type="button" onClick={() => {setAllPoints(value => !value);setPointPage(0);paging?.change({channelId:showingAll?(channel?.id||''):'',equipmentId:''});}}>{showingAll ? '返回通道点表' : '查看工程总点表'}</button></div>
      {paging&&<label>查找点位<input type="search" aria-label="查找已发布点位" maxLength={128} value={paging.filter.text} onChange={event=>paging.change({text:event.target.value})} placeholder="点名或点位 ID"/></label>}
      <div className="eg-published-table"><table aria-label="已发布逻辑点与输入绑定"><thead><tr><th>测点名称</th><th>类型 / 单位</th><th>采集输入绑定</th><th>业务设备</th></tr></thead><tbody>{(paging ? points : points.slice(pointPage * POINT_PAGE, (pointPage + 1) * POINT_PAGE)).map(point => <tr key={point.id}><td><strong>{point.name}</strong><details><summary>点位身份与历史策略</summary><code>{point.id}</code><p>{point.historyPolicy ? `值变化：${point.historyPolicy.onValueChange ? '记录' : '不记录'}；质量变化：${point.historyPolicy.onQualityChange ? '记录' : '不记录'}；周期：${point.historyPolicy.periodicMillis ?? '未设置'} ms` : '未配置历史记录策略'}</p></details></td><td>{pointTypes[point.type] || point.type}{point.unit && ` / ${point.unit}`}</td><td>{point.inputs.length ? point.inputs.map(input => <div key={input.bindingId}>{input.channelId} · IOA {input.ioa} · TypeId {input.typeId} · {input.enabled ? '启用' : '停用'}<details><summary>绑定身份</summary><code>{input.bindingId}</code></details></div>) : '无 IEC104 输入；其他协议来源需在高级运行模型核对'}</td><td>{data.directory?.equipment.filter(device => device.pointBindings.some(binding => binding.pointId === point.id)).map(device => device.name).join('、') || '未绑定业务设备'}</td></tr>)}</tbody></table></div>
      {!points.length && <p>当前范围没有逻辑点。</p>}<PointPager paging={paging}/>{!paging&&<Pager page={pointPage} count={points.length} size={POINT_PAGE} onChange={setPointPage} label="已发布点表分页"/>}
    </section></div></div>;
}
function EquipmentConfiguration({data,openReference,paging}) {
  const [query, setQuery] = useState(''), [page, setPage] = useState(0), [selected, setSelected] = useState('');
  const directory = data.directory;
  useEffect(()=>{if(!directory||!openReference?.equipmentId)return;const index=directory.equipment.findIndex(item=>item.equipmentId===openReference.equipmentId);setQuery('');setPage(index>=0?Math.floor(index/PAGE):0);setSelected(index>=0?openReference.equipmentId:'');},[Boolean(directory),openReference?.nonce,openReference?.equipmentId]);
  const matches = (directory?.equipment||[]).filter(device => `${device.name} ${device.code} ${device.category} ${equipmentLocation(directory, device)}`.toLowerCase().includes(query.toLowerCase()));
  const shown = matches.slice(page * PAGE, (page + 1) * PAGE), device = openReference?.equipmentId&&!directory?.equipment.some(item=>item.equipmentId===openReference.equipmentId)&&!selected?null:shown.find(item => item.equipmentId === selected) || shown[0];
  useEffect(()=>{if(paging&&device&&paging.filter.equipmentId!==device.equipmentId)paging.change({equipmentId:device.equipmentId,channelId:'',text:''});},[device?.equipmentId,paging?.filter.equipmentId]);
  if (!directory) return <p>此已发布修订尚无业务设备目录；采集通道和逻辑点可独立查看。</p>;
  return <div className="eg-published-acquisition"><aside className="eg-published-card" aria-label="已发布业务设备"><h2>业务设备</h2><label>查找设备<input type="search" aria-label="查找已发布业务设备" value={query} placeholder="名称、位置、类别或编码" onChange={event => {setQuery(event.target.value);setPage(0);}}/></label>
    {shown.map(item => <button type="button" className="eg-published-object" aria-pressed={device?.equipmentId === item.equipmentId} key={item.equipmentId} onClick={() => {setSelected(item.equipmentId);paging?.change({equipmentId:item.equipmentId,channelId:'',text:''});}}><strong>{item.name}</strong><small>{equipmentLocation(directory, item)}</small></button>)}{!matches.length && <p>没有匹配的设备。</p>}<Pager page={page} count={matches.length} onChange={setPage} label="已发布设备分页"/>
  </aside><section className="eg-published-card">{device ? <><h2>{device.name}</h2><p>{equipmentLocation(directory, device)}</p><p>{device.category} · {device.configurationStatus === 'ready' ? '已组态' : '待组态'}（配置状态）</p><h3>点位槽与绑定</h3>
    <div className="eg-published-table"><table aria-label="已发布设备点位绑定"><thead><tr><th>点位槽</th><th>逻辑点</th><th>类型 / 单位</th></tr></thead><tbody>{device.slots.map(slot => {const binding = device.pointBindings.find(item => item.slotId === slot.slotId), point = (!paging||paging.filter.equipmentId===device.equipmentId)?data.points.find(item => item.id === binding?.pointId):null;return <tr key={slot.slotId}><td>{slot.name}{slot.required && '（必填）'}</td><td>{point ? <>{point.name}<details><summary>逻辑点 ID</summary><code>{point.id}</code></details></> : binding ? <>{binding.pointId}<small>（不在当前点位页或引用缺失）</small></> : '尚未绑定'}</td><td>{slot.allowedPointTypes.map(type => pointTypes[type] || type).join(' / ')}{slot.unit && ` · ${slot.unit}`}</td></tr>;})}</tbody></table></div>
    <PointPager paging={paging}/><h3>静态属性</h3><dl className="eg-published-attributes">{device.attributeDefinitions.map(definition => {const value = device.attributeValues.find(item => item.attributeId === definition.attributeId);return <React.Fragment key={definition.attributeId}><dt>{definition.name}</dt><dd>{!value ? '未填写' : definition.type === 'enum' ? definition.enumOptions.find(option => option.key === value.value)?.label || value.value : definition.type === 'bool' ? value.value ? '是' : '否' : String(value.value)} {definition.unit}</dd></React.Fragment>;})}</dl><details><summary>设备稳定身份</summary><code>{device.equipmentId}</code></details>
  </> : <p>选择设备查看已发布属性与点位绑定。</p>}</section></div>;
}
export function PublishedConfigurationContent({data, section = 'overview', onSection, onRuntime,openReference,business,paging}) {
  const recognitionRecords=useMemo(()=>data.points.map(point=>({name:point.name,pointId:point.id,channelId:point.inputs.length===1?point.inputs[0].channelId:undefined})),[data.points]);
  return <>{section === 'overview' ? <><div className="eg-published-stats">{[['采集通道', data.channels.length], ['逻辑点', data.pointCount ?? data.points.length], ...(business==='forward'?[]:[['业务设备', data.directory?.equipment.length ?? 0], ['站点', data.directory?.stations.length ?? 0]])].map(([label, count]) => <div className="eg-published-card" key={label}><strong>{count}</strong><span>{label}</span></div>)}</div><section className="eg-published-card"><h2>查看当前配置</h2><p>以下内容来自中心已发布修订，配置启用不代表设备在线或节点已实际生效。</p>{business==='auxiliary'&&<p>辅控模块：{data.directory?auxiliaryModules.filter(module=>enabledModulesFor(data.directory).includes(module.id)).map(module=>module.label).join('、')||'未启用业务模块':'未配置设备目录'}</p>}<div className="eg-published-actions"><button type="button" onClick={() => onSection?.('acquisition')}>查看采集配置与点表</button>{business!=='forward'&&<button type="button" onClick={() => onSection?.('equipment')}>查看站点与设备</button>}<button type="button" disabled={!onRuntime} onClick={onRuntime}>{business==='forward'?'查看实时数据':'进入运行监控'}</button></div></section><PointRecognitionPanel records={recognitionRecords} sourceLabel={paging?'本页逻辑点样例':'已发布逻辑点'}/></> : section === 'equipment' && business!=='forward' ? <EquipmentConfiguration data={data} openReference={openReference} paging={paging}/> : <ChannelConfiguration data={data} paging={paging}/>}</>;
}
export function PublishedConfiguration({context,pointMaintenance=false,onStartEditing}) {
  const callbacks = useRef(context);callbacks.current = context;
  const [result, setResult] = useState(null), [message, setMessage] = useState(''), [busy, setBusy] = useState(false), [refresh, setRefresh] = useState(0);
  const [selection,setSelection]=useState(null);
  const pinnedVersion=useRef(null);
  const [foreground, setForeground] = useState(!globalThis.document?.hidden);
  const projectId = context.project?.projectId, revisionId = context.project?.activeRevisionId;
  const scope = `${context.epoch}:${projectId}:${revisionId}`, visible = context.visible && foreground;
  const client = useMemo(() => createPublishedPageClient({projectId, revisionId}), [projectId, revisionId]);
  const selectionScope=`${scope}:${context.section}:${refresh}`;
  const current=selection?.scope===selectionScope?selection:{scope:selectionScope,filter:{channelId:'',equipmentId:'',text:''},cursors:[''],index:0};
  const requestKey=JSON.stringify([selectionScope,current.filter,current.cursors[current.index]]);
  const change=patch=>setSelection(previous=>({scope:selectionScope,filter:{...(previous?.scope===selectionScope?previous.filter:current.filter),...patch},cursors:[''],index:0}));
  const pageOptions={...current.filter,afterPointId:current.cursors[current.index],limit:50};
  useEffect(() => {const change = () => {setForeground(!document.hidden);setResult(null);};document.addEventListener('visibilitychange', change);return () => document.removeEventListener('visibilitychange', change);}, []);
  useEffect(() => {
    setMessage('');if (!visible || !projectId || !revisionId) {setResult(null);return;}
    let stopped = false, inflight = false;const controller = new AbortController();
    async function load() {if (stopped || inflight) return;inflight = true;setBusy(true);
      try {
        const expectedRevisionRowVersion=pinnedVersion.current?.scope===`${scope}:${refresh}`?pinnedVersion.current.version:'';
        const data = await client.read({...pageOptions,expectedRevisionRowVersion},controller.signal);
        if (!stopped) {pinnedVersion.current={scope:`${scope}:${refresh}`,version:data.revisionRowVersion};setResult({scope, requestKey, data});setMessage('已读取当前授权的已发布配置。');}}
      catch (error) {if (!stopped) {setResult(null);setMessage(error.message);if (error.status === 401) callbacks.current.onSessionExpired?.();}}
      finally {inflight = false;if (!stopped) setBusy(false);}
    }
    const launch=setTimeout(()=>void load(),150);const timer = setInterval(() => void load(), 15000);
    return () => {stopped = true;controller.abort();clearTimeout(launch);clearInterval(timer);};
  }, [client, scope, visible, refresh, requestKey]);
  if (!context.visible) return null;
  const matched=visible&&result?.scope===scope&&result.requestKey===requestKey;
  const data = visible && result?.scope===scope ? (matched?result.data:{...result.data,points:[],nextAfterPointId:null,filter:current.filter}) : null;
  const paging={filter:current.filter,index:current.index,busy:busy||!matched,count:data?.points.length||0,total:data?.pointCount||0,nextAfterPointId:data?.nextAfterPointId,
    change,first:()=>setSelection({...current,index:0}),previous:()=>setSelection({...current,index:Math.max(0,current.index-1)}),
    next:()=>{if(data?.nextAfterPointId)setSelection({...current,cursors:[...current.cursors.slice(0,current.index+1),data.nextAfterPointId],index:current.index+1});}};
  const title = pointMaintenance ? '采集点维护' : context.section === 'acquisition' ? '采集配置'
    : context.section === 'equipment' && context.business!=='forward' ? '站点与设备' : '工程概况';
  return <section className="eg-published" aria-label="已发布配置只读浏览">
    <header className="eg-published-heading pc-module-header">
      <div><h1>{title}</h1><p>已发布配置 · 只读浏览</p></div>
      <div className="eg-published-actions">
        <button type="button" disabled={busy || !visible || !revisionId} onClick={() => {setResult(null);setRefresh(value => value + 1);callbacks.current.onRefreshProject?.();}}>刷新已发布配置</button>
        {onStartEditing&&<button type="button" disabled={!visible || !revisionId || context.locked} onClick={onStartEditing}>开始编辑</button>}
      </div>
    </header>
    <div className="pc-module-body pc-module-body--inset">
    <PublicationVersions className="eg-published-versions" versions={context.versions || publicationVersions({
      draftRevisionId:context.draftRevisionId, activeRevisionId:revisionId, hasDrafts:context.hasDrafts})}/>
    <p role="status">{busy && !data ? '正在读取已发布配置…' : message || (revisionId ? '刷新后读取当前授权配置。' : '此工程尚未发布，请开始配置。')}</p>
    {context.openReference?.equipmentId&&<p>来自设备：{context.openReference.equipmentName||context.openReference.equipmentId} <button type="button" onClick={context.onReturn}>返回设备详情</button>{data?.directory&&!data.directory.equipment.some(item=>item.equipmentId===context.openReference.equipmentId)&&' · 当前版本中未找到此设备'}</p>}
    {data && <PublishedConfigurationContent key={scope} paging={paging} business={context.business} data={data} section={context.section} openReference={context.openReference} onSection={context.onSection} onRuntime={context.onRuntime}/>}
    </div>
  </section>;
}
