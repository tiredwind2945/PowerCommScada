import {firstLogPage,logPageRequest} from './log-pagination.mjs';
import React, {useEffect,useMemo,useRef,useState} from 'react';
import {createDataClient} from '../data/client.mjs';
import {LogPagination,LogWorkspace} from './LogWorkspace.jsx';
import {Message} from './components.jsx';
import {LogHeader,LogTimeFilters} from './LogTimeFilters.jsx';
import {logTimeBounds,logTimeFields} from './log-time.mjs';
import {soeDisplayTime,soeEventTime,soeValueText,SoeDisclosure,SoeIncidentList} from './SoeContinuitySummary.jsx';
import {SOE_DIAGNOSTIC_ACTIONS,confirmedBackfill,eventInstant,eventInstantMillis,managedSoeIncidents} from './managed-soe.mjs';

const day=86400000;
export function ManagedSoePanel({context, audit, tabs, sharedTime, onTime, onUnauthorized}) {
  const {projectId,activeRevisionId,visible}=context;
  const data=useMemo(()=>createDataClient({projectId,purpose:'history'}),[projectId]);
  const [health,setHealth]=useState(null),[healthError,setHealthError]=useState(''),[healthBusy,setHealthBusy]=useState(false);
  const [text,setText]=useState(''),[finding,setFinding]=useState(null),[options,setOptions]=useState([]),[next,setNext]=useState(null);
  const [point,setPoint]=useState(null),[page,setPage]=useState(null),[scope,setScope]=useState(null),
    [time,setTime]=useState(()=>sharedTime||{preset:'all'}),[busy,setBusy]=useState(false),[message,setMessage]=useState('');
  const [draftingTime,setDraftingTime]=useState(false);
  const [searchBusy,setSearchBusy]=useState(false),[searchNote,setSearchNote]=useState('');
  const requests=useRef({});const auth=useRef(onUnauthorized);auth.current=onUnauthorized;
  function begin(key) {
    requests.current[key]?.abort();
    const control=new AbortController();requests.current[key]=control;return control;
  }
  const close=useRef(()=>{});close.current=()=>{for(const c of Object.values(requests.current))c.abort();};
  useEffect(()=>{if(visible){void refreshHealth();void read();}return()=>close.current();},[visible,projectId,activeRevisionId,audit]);
  async function refreshHealth() {
    const c=begin('health');setHealth(null);setHealthError('');setHealthBusy(true);
    try {
      const now=Date.now();
      const audits=await Promise.all(SOE_DIAGNOSTIC_ACTIONS.map(action=>audit.list('audit',{
        action,order:'desc',fromUtc:new Date(now-day).toISOString(),untilUtc:new Date(now+1).toISOString(),limit:50,
      },c.signal)));
      // Catalog reads use existing authorization. Audit remains useful without a name directory.
      let channels=[], moreNames=false;
      try {
        const directory=await data.channels({projectId,expectedActiveRevisionId:activeRevisionId,limit:100},c.signal);
        channels=directory.channels;moreNames=!!directory.nextAfterChannelKey;
      } catch (e) {
        if(c.signal.aborted) return;
        if(e.status===401){auth.current?.(e);return;}
        moreNames=true;
      }
      if(!c.signal.aborted)setHealth({rows:managedSoeIncidents(audits.flatMap(x=>x.audit),projectId,channels),
        limited:moreNames||audits.some(x=>x.nextAfter)});
    } catch(e) {
      if(!c.signal.aborted){setHealthError(e.message||'链路诊断读取失败。');if([401,403].includes(e.status))auth.current?.(e);}
    } finally {if(!c.signal.aborted)setHealthBusy(false);}
  }
  const appliedTime=useRef(time);
  function apply(filters={}) {
    if ('point' in filters) setPoint(filters.point);
    if ('scope' in filters) {setScope(filters.scope);setDraftingTime(false);}
    if ('time' in filters) {setTime(filters.time);appliedTime.current=filters.time;onTime?.(filters.time);}
    void read(null,filters);
  }
  function applyTime(next) {
    try {rangeOf(next,null);apply({time:next,scope:null});}
    catch (e) {setMessage(e.message);}
  }
  function draftTime(key,value) {
    setTime(current=>({...(current.preset==='custom'?current:logTimeFields(current)),preset:'custom',...(key?{[key]:value}:{})}));
  }
  const applyCurrent=useRef(apply);applyCurrent.current=apply;
  function clearPoint(all=false) {
    requests.current.search?.abort();setSearchBusy(false);setSearchNote('');
    setText('');setFinding(null);setOptions([]);setNext(null);apply({point:null,...(all?{time:{preset:'all'},scope:null}:{})});
  }
  async function search(append=false) {
    const q=append?finding:text.trim();
    if(!q){clearPoint();return;}
    const c=begin('search');setSearchBusy(true);setSearchNote('');
    if(!append){setOptions([]);setNext(null);}
    try {
      const result=await data.points({projectId,expectedActiveRevisionId:activeRevisionId,q,limit:50,
        ...(append&&next?{afterPointId:next}:{})},c.signal);
      if(c.signal.aborted)return;
      const found=result.points.filter(p=>p.canReadHistory && p.historySources.includes('events'));
      setOptions(previous=>append?[...previous,...found].slice(0,200):found);
      setFinding(q);setNext(append&&options.length+found.length>=200?null:result.nextAfterPointId);
      if(!append&&found.length===1&&!result.nextAfterPointId)applyCurrent.current({point:found[0]});
      if(!found.length)setSearchNote(result.nextAfterPointId?'这批没有匹配点位，可以继续找或缩小范围。':'没找到可查事件的点位，试试换个名称。');
      else if(found.length>1||result.nextAfterPointId)setSearchNote('选择点位筛选事件。');
    } catch(e) {
      if(!c.signal.aborted){setSearchNote(e.message||'点位查询失败。');if(e.status===401)auth.current?.(e);}
    } finally{if(!c.signal.aborted)setSearchBusy(false);}
  }
  const rangeOf=(selection,selectedScope)=>{
    const now=Date.now(),bounds=selectedScope?{from:selectedScope.start,until:selectedScope.end}:logTimeBounds(selection,now);
    if((bounds.from??0)>=(bounds.until??now))throw Error('开始时间须早于结束时间。');
    return {from:eventInstant(bounds.from??0),through:eventInstant(bounds.until??now)};
  };
  async function read(step,filters={}) {
    const selectedPoint=step?page.pointMeta:'point' in filters?filters.point:point;
    const selectedScope=step?page.scope:'scope' in filters?filters.scope:scope;
    let range;
    try {range=step?page.range:rangeOf(filters.time??appliedTime.current,selectedScope);}
    catch(e){setMessage(e.message);return;}
    const c=begin('page');
    setBusy(true);setMessage('');if(!step)setPage(null);
    try {
      const loaded=await data.history(selectedPoint?.pointId??'','events',range,step?.cursor??null,c.signal,50,true);
      if(c.signal.aborted)return;
      const samples=selectedScope?loaded.samples.filter(s=>s.nodeId===selectedScope.node &&
        (!selectedScope.channel||s.event.channelId===selectedScope.channel)):loaded.samples;
      setPage({...loaded,range,scope:selectedScope,pointMeta:selectedPoint,samples,paging:step||firstLogPage});
      if(!samples.length&&loaded.nextAfter)setMessage('本页没有这条链路的事件，可继续翻页。');
    } catch (e) {
      if(!c.signal.aborted){setPage(null);setMessage(e.message||'中心事件历史暂不可用。');if(e.status===401)auth.current?.(e);}
    } finally{if(!c.signal.aborted)setBusy(false);}
  }
  const records=(page?.samples??[]).map(sample=>{
    const e=sample.event, backfill=confirmedBackfill(sample,page.scope), sourceTime=soeEventTime(e.sourceTime);
    const trusted=e.quality.validity==='good'&&e.quality.freshness!=='stale'&&!e.quality.substituted;
    const quality=e.quality.validity==='bad'?'数据无效':e.quality.validity==='suspect'?'数据可疑'
      :e.quality.freshness==='stale'?'数据陈旧':e.quality.substituted?'替代值':null;
    return {id:[sample.nodeId,sample.streamId,e.sequence].join(':'),time:soeEventTime(e.receivedTime),
      source:sample.pointName||'点位名称未记录',
      content:<>{soeValueText(e.value,trusted?sample.pointStateSemantics:null,sample.pointUnit)}
        {quality&&<small className="pc-log-level" data-level="warning">{quality}</small>}{backfill&&<small>断线期间的记录，恢复后已收到</small>}</>,
      details:<dl className="pc-log-detail-meta">
        <div><dt>中心收到时间</dt><dd>{soeEventTime(sample.centerIngestedAt)||'未记录'}</dd></div>
        <div><dt>设备记录的时间</dt><dd>{sourceTime||'—'}{e.sourceTime?.trust==='untrusted'&&'（时钟不可信）'}</dd></div>
        <div><dt>事件序号</dt><dd>{e.sequence}</dd></div>
      </dl>};
  });
  const renderIncident=row=>{
    const fallback=row.name==='节点名称未核验'||row.name==='采集通道名称未核验';
    const label=row.kind==='source'?'采集通道断线':row.kind==='center'?'采集节点与中心断线':'诊断记录不完整';
    return <li key={row.id}>
      <strong>{label}{!fallback&&row.name?` · ${row.name}`:''}</strong>
      <p>{soeDisplayTime(row.start)}{row.kind!=='journal'&&` · ${row.end?`恢复于 ${soeDisplayTime(row.end)}`:'此后暂无可核对的恢复记录'}`}</p>
      {row.kind==='journal'
        ? row.lost&&<p>缺少 {row.lost} 条诊断记录，不表示丢了同样多的事件。</p>
        : <button type="button" disabled={busy} onClick={()=>apply({scope:row})}>查询这段时间</button>}
    </li>;
  };
  const retention=page?.retainedFrom, wasPruned=retention&&eventInstantMillis(page.range.from)<eventInstantMillis(retention);
  const notice=healthError?'读取失败':healthBusy?'读取中…':health?.rows.length?`最近 24 小时有 ${health.rows.length} 条提示`:null;
  const summary=<>
    <SoeDisclosure status={notice} warning={!!healthError||!!health?.rows.length}>
      {healthError&&<Message error>{healthError}</Message>}
      {healthBusy&&<p role="status">正在读取链路诊断…</p>}
      {health&&!health.rows.length&&<p>最近 24 小时的可查记录中，未发现断线。</p>}
      {health?.limited&&<p className="pc-iam-muted">这里只显示最近能核对的记录。</p>}
      {health&&<SoeIncidentList rows={health.rows} render={renderIncident}/>}
      {!!health?.rows.length&&<p className="pc-iam-muted">连接恢复不表示事件已经补齐。</p>}
      {retention&&<p className="pc-iam-muted">此点位的历史保留起点：{soeEventTime(retention)}。</p>}
    </SoeDisclosure>
    {wasPruned&&<p className="pc-soe-inline-note">所选时段中，有较早的记录已被清理。</p>}
  </>;
  const filters=<>
    <form className="pc-soe-query" aria-label="事件查询" onSubmit={e=>{e.preventDefault();void search();}}>
      <div className="pc-soe-search">
        <label><span>{point?'点位搜索':'点位：全部'}</span><input aria-label="点位名称" value={text} onChange={e=>setText(e.target.value)} maxLength={128} placeholder="输入点位名称" disabled={searchBusy}/></label>
        <button type="submit" disabled={searchBusy||!text.trim()}>搜索</button>
      </div>
      {!!options.length&&<div className="pc-soe-point">
        <label><span>点位筛选</span><select aria-label="选择点位" value={options.some(p=>p.pointId===point?.pointId)?point.pointId:''} disabled={searchBusy}
          onChange={e=>apply({point:options.find(p=>p.pointId===e.target.value)||null})}>
          <option value="">全部点位</option>{options.map(p=><option key={p.pointId} value={p.pointId}>{p.name}</option>)}
        </select></label>
      </div>}
      {next&&<button type="button" disabled={searchBusy} onClick={()=>void search(true)}>更多结果</button>}
      {point&&<button type="button" onClick={()=>clearPoint()}>恢复全部点位</button>}
    </form>
    {point&&!options.some(option=>option.pointId===point.pointId)&&<p className="pc-soe-inline-note">当前点位：{point.name}</p>}
    <form aria-label="事件时间筛选" onSubmit={e=>{e.preventDefault();if(!busy)applyTime(time);}}>
      <LogTimeFilters value={scope&&!draftingTime?{preset:'incident'}:time} busy={busy} onPreset={preset=>applyTime({preset})}
        onDraft={(key,value)=>{if(scope&&!draftingTime){setDraftingTime(true);setTime({preset:'custom',from:'',until:''});}
          else draftTime(key,value);}}
        onClear={()=>clearPoint(true)}
        actions={(!scope||draftingTime)&&time.preset==='custom'&&<button className="pc-iam-primary" type="submit" disabled={busy}>查询</button>}/>
    </form>
    {searchNote&&<p className="pc-soe-inline-note" role="status">{searchNote}</p>}
    {scope&&<div className="pc-iam-actions pc-soe-selection"><span>所选中断：{scope.name} · {soeDisplayTime(scope.start)} 起</span>
      <button type="button" disabled={busy} onClick={()=>apply({scope:null})}>取消时段限定</button></div>}
  </>;
  const pagination=page&&(records.length>0||page.paging.number>1||page.nextAfter)&&<LogPagination cursorOnly label="事件分页" number={page?.paging.number||1} count={records.length}
    hasNext={!!page?.nextAfter} busy={busy||!page} onPage={number=>{
      const step=logPageRequest(page?.paging,number,page?.nextAfter);if(step)void read(step);
    }}/>;
  return <LogWorkspace toolbar={<LogHeader tabs={tabs} busy={busy} onRefresh={()=>{void read();void refreshHealth();}}/>}
    eventView="managed"
    emptyText={page?'当前范围没有事件。':message?'未能读取事件。':'正在加载事件…'}
    filters={filters} beforeTable={summary} message={message} records={records} busy={busy} loaded={!!page} pagination={pagination}/>;
}
