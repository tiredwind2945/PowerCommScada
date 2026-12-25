import React,{useState,useEffect,useRef,useMemo} from 'react';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
import {EditorDialog} from './ComponentPanels.jsx';
import {SceneSvg} from './SceneSvg.jsx';
import {graphVersionClient,assertGraphUnchanged,checkGraphScope,pendingGraphRestore,restoreGraphDraft,reconcileGraphDraft} from './graph-versions.mjs';
import {preflightGraph} from './graph-preflight.mjs';
import {compareGraphs,locateChange} from './graph-compare.mjs';
import './primary-wiring.css';
import './graph-versions.css';

const labels=['版本记录','历史比对','发布前校验','联合回滚'];
const changes={added:'新增',changed:'修改',removed:'移除'};
const status=(v,active)=>v.revisionId===active?'当前生效':v.status==='draft'?'草稿':'已发布';
const describe=(v,active)=>'修订 '+v.revisionNumber+' · '+status(v,active);
const date=s=>new Date(s).toLocaleString('zh-CN',{hour12:false});
const getScene=(doc,id)=>doc?.screens.find(r=>r.screenId===id)?.scene;

function Sheet({doc,target,caption}) {
  const scene=getScene(doc,target.screenId);
  const selected=target.elementId && scene?.elements.some(e=>e.id===target.elementId);
  return <div className="sc-primary-canvas">
    <header><strong>{caption} · 修订 {doc.version.revisionNumber}</strong>
      <span>{scene?.name || '该版本无此画面'}</span></header>
    <div className="sc-primary-paper">{scene && <SceneSvg scene={scene} hideNavigation selection={selected?[target.elementId]:[]}/>}</div>
  </div>;
}

function VersionList({page,current,selected,select,inspect,openDraft,more}) {
  return <section className="sc-primary-column">
    <header><strong>工程修订</strong><span>按修订号倒序排列</span></header>
    <div className="sc-primary-scroll">
      {page.versions.map(v=><div key={v.revisionId} className="sc-version-row" data-current={v.revisionId===selected}>
        <button type="button" aria-pressed={v.revisionId===selected} onClick={()=>select(v.revisionId)}>
          <strong>修订 {v.revisionNumber}　{status(v,page.activeRevisionId)}</strong>
          <time>{date(v.updatedAtUtc)}</time>
          <span>{v.changeNote || '无变更说明'}</span>
          <small>{v.revisionId}{current===v.revisionId?' · 正在编辑':''}</small>
        </button>
        <div className="sc-primary-actions">
          <button type="button" disabled={page.versions.length<2} onClick={()=>inspect(v.revisionId)}>设为比对基准</button>
          {v.status==='draft' && v.revisionId!==current && openDraft &&
            <button type="button" onClick={()=>openDraft(v)}>打开草稿</button>}
        </div>
      </div>)}
      {page.nextBeforeRevisionNumber && <button type="button" onClick={more}>加载更早的版本</button>}
    </div>
  </section>;
}

function ChangeList({diff,locate}) {
  const [filter,setFilter]=useState(''),[search,query]=useState(''),[limit,expand]=useState(100);
  const needle=search.trim().toLowerCase();
  const rows=diff.rows.filter(r=>(!filter || filter===r.kind) &&
    (!needle || [r.screenName,r.title,r.kind,...r.details].join(' ').toLowerCase().includes(needle)));
  return <section className="sc-primary-column">
    <header><strong>差异明细</strong><span>{diff.screenCount} 张画面有变化</span></header>
    <div className="sc-primary-actions">
      <select aria-label="差异类型" value={filter} onChange={e=>setFilter(e.target.value)}>
        <option value="">全部类型</option>
        {[...new Set(diff.rows.map(r=>r.kind))].map(k=><option key={k}>{k}</option>)}
      </select>
      <input type="search" aria-label="搜索差异" placeholder="设备、画面或节点" value={search} onChange={e=>query(e.target.value)}/>
    </div>
    <div className="sc-primary-scroll">
      {!rows.length && <p>{diff.rows.length?'没有符合条件的变更。':'两个版本的图模内容相同。'}</p>}
      {rows.slice(0,limit).map((r,i)=><button type="button" key={i} className="sc-primary-change" onClick={()=>locate(r)}>
        <strong data-warn={r.action==='removed'}>{changes[r.action]}</strong>
        <span>{r.kind} · {r.title}
          {r.screenName && <small>{r.screenName}</small>}
          {r.details.map((s,n)=><small key={n}>{s}</small>)}
        </span>
      </button>)}
      {rows.length>limit && <button type="button" onClick={()=>expand(limit+100)}>继续显示差异</button>}
    </div>
  </section>;
}

function PublicationCheck({report,doc,locate}) {
  const [station,choose]=useState(''),[onlyErrors,filter]=useState(false),[limit,more]=useState(100);
  const stations=new Map(report.stations.map(s=>[s.stationId,s.name]));
  const issues=report.issues.filter(i=>(!station || i.stationId===station) && (!onlyErrors || i.severity==='error'));
  return <section className="sc-primary-column">
    <header><strong>错误 {report.errors}　提示 {report.warnings}</strong>
      <span>服务端已校验　{report.pointCount} 个点位</span></header>
    <div className="sc-primary-actions">
      <select aria-label="筛选校验站点" value={station} onChange={e=>choose(e.target.value)}>
        <option value="">全部站点</option>
        {report.stations.map(s=><option key={s.stationId} value={s.stationId}>{s.name}</option>)}
      </select>
      <label><input type="checkbox" checked={onlyErrors} onChange={e=>filter(e.target.checked)}/>只看错误</label>
    </div>
    <div className="sc-primary-scroll">
      {!!report.stations.length && <table><thead><tr><th>站点</th><th>设备</th><th>节点</th><th>接线一致</th></tr></thead>
        <tbody>{report.stations.filter(s=>!station || s.stationId===station).map(({name,stationId,coverage:c})=>
          <tr key={stationId}><td>{name}</td><td>{c.devices} / {c.deviceCount}</td><td>{c.nodes} / {c.nodeCount}</td><td>{c.leads} / {c.leadCount}</td></tr>)}</tbody>
      </table>}
      {!issues.length && <p>{report.issues.length?'此筛选范围内没有问题。':'未发现阻止发布的图模问题。'}</p>}
      {issues.slice(0,limit).map((i,n)=><button type="button" key={n} className="sc-primary-change" onClick={()=>locate(i)}>
        <strong data-warn={i.severity==='error'}>{i.severity==='error'?'错误':'提示'}</strong>
        <span>{getScene(doc,i.screenId)?.name || stations.get(i.stationId) || '工程'}　{i.message}</span>
      </button>)}
      {issues.length>limit && <button type="button" onClick={()=>more(limit+100)}>继续显示问题</button>}
    </div>
  </section>;
}

export function GraphVersionDialog({context,screens,preferred,onClose,onAction}) {
  const current=context.revisionId,api=useMemo(()=>graphVersionClient(context),[context.projectId,context.csrfToken]);
  const [tab,show]=useState(0),[page,list]=useState(null),[left,from]=useState(''),[right,to]=useState('');
  const [data,display]=useState(null),[target,focus]=useState({}),[busy,wait]=useState('正在读取版本记录…');
  const [error,fail]=useState(''),[revoked,block]=useState(false),[note,edit]=useState(''),[approved,approve]=useState(false);
  const [pending,protect]=useState(()=>pendingGraphRestore(context));
  const active=useRef(null),writing=useRef(false),expired=useRef(null);
  expired.current=context.onSessionExpired;
  const live=page?.activeRevisionId;
  const versions=page?.versions||[];
  const draft=versions.find(v=>v.revisionId===current && v.status==='draft');
  const history=versions.filter(v=>v.status==='published' && v.revisionId!==live);
  const canOpen=typeof context.onGraphDraft==='function';
  const canPublish=!!context.onGraphPublish && !context.graphPublishBlocked;
  const {a,b,diff,report}=data||{};
  const names=new Map([...(b?.screens||[]),...(a?.screens||[])].map(r=>[r.screenId,r.scene.name]));
  function revoke() {
    active.current?.abort();block(true);list(null);display(null);wait('');approve(false);
    fail('授权已变化，请重新进入图模版本。');
  }
  async function run(message,work,write=false) {
    if (writing.current || revoked) return;
    active.current?.abort();
    const controller=active.current=new AbortController(),{signal}=controller;
    writing.current=write;
    wait(message);fail('');approve(false);
    const timeout=setTimeout(()=>controller.abort(),90000);
    try {await work(signal);}
    catch (e) {
      if (active.current!==controller) return;
      if (e.status===403 || e.status===401) {
        revoke();
        if (e.status===401) expired.current?.();
      } else {
        fail(signal.aborted?'操作超时，请核对原记录。':e.message);
        if (write) display(null);
      }
    } finally {
      clearTimeout(timeout);
      if (active.current===controller) {
        active.current=null;writing.current=false;wait('');
        protect(pendingGraphRestore(context));
      }
    }
  }
  const [serial,refresh]=useState(0);
  function reset() {display(null);fail('');approve(false);refresh(n=>n+1);}
  function choose(id) {
    reset();to(id);
    if (tab===3) edit('恢复修订 '+versions.find(v=>v.revisionId===id)?.revisionNumber+' 的画面和设备目录');
  }
  function switchTab(i,base) {
    const primary=draft?.revisionId || live || versions[0]?.revisionId;
    reset();show(i);
    if (i===0) {to(right||primary);return;}
    if (i===2) {to(current);from(live);return;}
    if (i===3) {
      const source=history.find(v=>v.revisionId===right)||history.find(v=>v.revisionId===left)||history[0];
      from(live);to(source.revisionId);
      edit('恢复修订 '+source.revisionNumber+' 的画面和设备目录');
      return;
    }
    const lhs=base || (right!==live && live) || versions.find(v=>v.revisionId!==right)?.revisionId;
    from(lhs);
    to(base && primary!==base ? primary : right!==lhs ? right : versions.find(v=>v.revisionId!==lhs)?.revisionId);
  }
  function readList(append=false) {
    if (!append) {list(null);reset();show(0);}
    run('正在读取版本记录…',async signal=>{
      const next=await api.list(signal,append?page.nextBeforeRevisionNumber:null);
      if (append) checkGraphScope(page,next);
      const entries=new Map((append?versions:[]).map(v=>[v.revisionId,v]));
      for (const v of next.versions) entries.set(v.revisionId,v);
      for (const id of new Set([current,next.activeRevisionId])) if (id && !entries.has(id)) {
        let doc;
        try {doc=await api.get(id,signal);}
        catch (error) {
          // Another user may have published while this editor still has
          // an older draft open. Keep access to the new baseline.
          if (id!==next.activeRevisionId && [404,409].includes(error.status)) continue;
          throw error;
        }
        checkGraphScope(next,doc);
        entries.set(id,doc.version);
      }
      signal.throwIfAborted();
      if (!append) to(entries.has(current)?current:next.activeRevisionId || next.versions[0]?.revisionId || '');
      list({...next,versions:[...entries.values()].sort((x,y)=>BigInt(x.revisionNumber)>BigInt(y.revisionNumber)?-1:1)});
    });
  }
  useEffect(()=>{
    const off=subscribeAuthorityInvalidation(revoke);
    if (!pending) readList();else wait('');
    return ()=>{off();active.current?.abort();active.current=null;};
  },[api]);
  useEffect(()=>{
    if (!page || !right || pending || revoked) return;
    display(null);
    run(tab===2?'正在校验所有站点、画面和绑定来源…':'正在读取图模内容…',async signal=>{
      const read=async id=>{
        const doc=await api.get(id,signal);
        checkGraphScope(page,doc);
        const prior=versions.find(v=>v.revisionId===id);
        if (!prior || prior.revisionRowVersion!==doc.version.revisionRowVersion || prior.status!==doc.version.status)
          throw Error('版本列表已过期，请重新读取。');
        return doc;
      };
      const [a,b]=await Promise.all([tab && left ? read(left):null,read(right)]);
      signal.throwIfAborted();
      const diff=a ? compareGraphs(a,b):null;
      const report=tab===2 ? await preflightGraph({snapshot:b,client:api,screens,signal}):null;
      signal.throwIfAborted();
      const ids=[...b.screens,...(a?.screens||[])].map(r=>r.screenId);
      const initial=ids.includes(preferred)?preferred:ids[0];
      focus({screenId:diff?.rows.find(r=>r.screenId)?.screenId || initial});
      display({a,b,diff,report});
    });
  },[page,tab,left,right,serial,pending,revoked]);
  function locate(row) {
    const dest=locateChange(row,a||b,b,target.screenId);
    if (dest.screenId) focus(dest);
  }
  function openDraft(v) {onAction({draft:v});}
  const blocked=!!busy || revoked || (pending ? pending.invalid : !data || !!error ||
    (tab===0 && versions.length<2 && !draft) ||
    (tab===2 && (!canPublish || report?.errors || !approved)) ||
    (tab===3 && (!approved || !note.trim() || !canOpen || !diff?.rows.length)));
  const action=pending?'核查回滚草稿':tab===3?'创建回滚草稿':tab===2?'联合发布图模':
    tab===1?'返回版本记录':versions.length<2?'校验当前草稿':'比对版本';
  function submit() {
    if (blocked || active.current) return;
    if (!pending && tab<2) {switchTab(tab===1?0:versions.length<2?2:1);return;}
    run(pending?'正在核查原草稿号…':tab===2?'正在复核待发布修订…':'正在创建独立回滚草稿…',async signal=>{
      const args={client:api,context,signal};
      if (pending || tab===3) {
        const doc=pending ? await reconcileGraphDraft(args) : await restoreGraphDraft({...args,source:b,changeNote:note});
        signal.throwIfAborted();
        openDraft(doc.version);
      } else {
        assertGraphUnchanged(b,await api.get(right,signal));
        signal.throwIfAborted();
        onAction({publish:report.proof});
      }
    },true);
  }
  function picker(title,id,items,select) {
    return <label>{title}<select value={id} aria-label={title} onChange={e=>select(e.target.value)}>
      {items.map(v=><option key={v.revisionId} value={v.revisionId}>{describe(v,live)}</option>)}
    </select></label>;
  }
  return <EditorDialog title="图模版本管理" description="同一修订中的画面和设备目录一起管理。回滚先创建独立草稿，发布后才切换生效版本。"
    onClose={()=>{if (!writing.current) onClose();}} action={action} disabled={!!blocked} onSubmit={submit}>
    <div className="sc-primary-wiring sc-graph-versions">
      <fieldset disabled={!!busy || revoked} className="sc-primary-content">
        {pending ? <div role="alert">
          {pending.invalid?'回滚记录不完整，请先核查原操作。':'回滚草稿结果待核验，草稿号 '+pending.revisionId+'。只查询原号，不会重复创建。'}
        </div> : <div className="sc-primary-actions">
          {labels.map((name,i)=><button type="button" key={name} aria-pressed={tab===i}
            disabled={!page || i===1 && versions.length<2 || i===2 && !draft || i===3 && (!live || !history.length || !canOpen)}
            onClick={()=>switchTab(i)}>{name}</button>)}
          <button type="button" onClick={()=>readList()}>刷新版本</button>
          {page && <span>工程版本 {page.projectRowVersion}　{live?'生效修订 '+versions.find(v=>v.revisionId===live)?.revisionNumber:'尚未发布'}</span>}
        </div>}
        {busy && <div role="status">{busy}</div>}
        {error && <div role="alert">{error}</div>}
        {page && current && !draft && !pending && <div role="alert">当前草稿已不在可发布列表中，请打开同一基线的草稿。</div>}
        {page && !versions.length && <p>暂无已保存的图模版本。</p>}
        {tab===1 && <div className="sc-primary-actions">
          {picker('比对基准',left,versions,id=>{reset();if (id===right) to(left);from(id);})}
          {picker('目标版本',right,versions,id=>{if (id===left) from(right);choose(id);})}
          <button type="button" onClick={()=>{reset();from(right);to(left);}}>交换版本</button>
        </div>}
        {!pending && tab===3 && live && <div className="sc-primary-actions">
          {picker('恢复到',right,history,choose)}
          <label className="sc-restore-note">回滚说明<input maxLength={500} value={note} onChange={e=>{edit(e.target.value);approve(false);}}/></label>
        </div>}
        {page && !pending && tab===0 && error && !b && <VersionList page={page} current={current} selected={right}
          select={choose} inspect={id=>switchTab(1,id)} openDraft={canOpen?openDraft:null} more={()=>readList(true)}/>}
        {b && <>
          <div className="sc-primary-actions sc-graph-summary">
            <strong>{describe(b.version,live)}</strong>
            <span>{b.screens.length} 张画面　{b.directory?.stations.length||0} 个站点　{b.directory?.equipment.length||0} 台设备</span>
            {!!names.size && <select aria-label="图模预览画面" value={target.screenId||''} onChange={e=>focus({screenId:e.target.value})}>
              {[...names].map(([id,name])=><option key={id} value={id}>{name}</option>)}
            </select>}
            {diff && <span>新增 {diff.counts.added}　修改 {diff.counts.changed}　移除 {diff.counts.removed}</span>}
          </div>
          <div className="sc-graph-layout" data-mode={tab}>
            {tab===0 && <VersionList page={page} current={current} selected={right} select={choose}
              inspect={id=>switchTab(1,id)} openDraft={canOpen?openDraft:null} more={()=>readList(true)}/>}
            {a && tab!==2 && <Sheet doc={a} target={target} caption={tab===3?'当前生效':'比对基准'}/>}
            <Sheet doc={b} target={target} caption={['预览','目标版本','待发布','回滚后'][tab]}/>
            {diff && tab!==2 && <ChangeList diff={diff} locate={locate}/>}
            {report && <PublicationCheck report={report} doc={b} locate={locate}/>}
          </div>
          {tab===2 && (report.errors ? <div role="alert">存在阻止发布的错误，请修正草稿并重新校验。</div> :
            !canPublish ? <span>当前只能查看校验结果，不能发起发布。</span> :
            <label><input type="checkbox" aria-label="确认图模联合发布" checked={approved} onChange={e=>approve(e.target.checked)}/>
              已核对全部站点，同意将画面和设备目录随完整工程草稿一起发布。其他配置改动也会生效。</label>)}
          {tab===3 && (diff.rows.length ? <label className="sc-graph-confirm">
            <input type="checkbox" aria-label="确认创建回滚草稿" checked={approved} onChange={e=>approve(e.target.checked)}/>
            恢复所选历史版本的全部画面和设备目录，其他配置继承当前生效版本。保留已有草稿，创建后仍需校验和发布。
          </label> : <span>所选版本与生效图模相同，无需回滚。</span>)}
        </>}
      </fieldset>
    </div>
  </EditorDialog>;
}
