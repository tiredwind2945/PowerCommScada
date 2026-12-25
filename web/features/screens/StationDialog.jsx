import React,{useState,useMemo,useEffect,useRef} from 'react';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
import {lastWiringBatch,readScreenBatch} from './batch-save.mjs';
import {loadStationSnapshot,commitStation,readRollback} from './station-data.mjs';
import {prepareStation,selectStation} from './station-plan.mjs';
import {EditorDialog} from './ComponentPanels.jsx';
import {SceneSvg} from './SceneSvg.jsx';
import './primary-wiring.css';
import './station-review.css';

const tabs=['一致性校验','变更影响','批量同步','联合回滚'];
const modes={direct:'直接影响',port:'跨图端口',embed:'嵌入父图'};
const countErrors=r=>r.issues.filter(i=>i.severity==='error').length;
const sheetMap=records=>new Map(records.map(r=>[r.scene.screenId,r.scene]));
const allUpdates=p=>new Set(p.proposals.map(r=>r.scene.screenId));

function Results({report,onlyErrors,setFilter,name,locate}) {
  const errors=countErrors(report);
  const {devices,deviceCount,nodes,nodeCount,leads,leadCount}=report.coverage;
  const items=report.issues.filter(i=>!onlyErrors || i.severity==='error');
  return <>
    <header><strong>错误 {errors}　提示 {report.issues.length-errors}</strong>
      <label><input type="checkbox" checked={onlyErrors} onChange={e=>setFilter(e.target.checked)}/>只看错误</label></header>
    <div className="sc-station-summary">一次设备 {devices} / {deviceCount}　连接节点 {nodes} / {nodeCount}　接线一致 {leads} / {leadCount}</div>
    <div className="sc-primary-scroll">
      {!items.length && <p>{onlyErrors?'没有阻止同步的错误。':'本次校验未发现图模差异。'}</p>}
      {items.map((issue,i)=><button key={i} type="button" className="sc-primary-change"
        onClick={()=>locate(issue.screenId,issue.elementId)}>
        <strong data-warn={issue.severity==='error'}>{issue.severity==='error'?'错误':'提示'}</strong>
        <span>{name(issue.screenId)}　{issue.message}</span>
      </button>)}
    </div>
  </>;
}

function Impacts({plan,name,locate}) {
  return <>
    <header><strong>影响范围 · {plan.impacts.length} 张</strong><span>含关联画面，仅写入勾选项</span></header>
    <div className="sc-primary-scroll">
      {!plan.impacts.length && <p>未发现需要传播的接线变化。</p>}
      {plan.impacts.map(({screenId,kind,via,reasons})=><button key={screenId} className="sc-primary-change" type="button"
        onClick={()=>locate(screenId)}>
        <strong>{modes[kind]}</strong>
        <span><b>{name(screenId)}</b>
          {!!via.length && <small>{via.map(name).join(' → ')} → {name(screenId)}</small>}
          {reasons.map(reason=><small key={reason}>{reason}</small>)}
        </span>
      </button>)}
    </div>
  </>;
}

function Choices({prepared,plan,selected,pick,options,setOptions,locate,name}) {
  return <>
    <div className="sc-primary-actions sc-station-choices">
      <button type="button" onClick={()=>pick(allUpdates(prepared))}>全选</button>
      <button type="button" onClick={()=>pick(new Set())}>清空选择</button>
      <label><input type="checkbox" checked={options.fill} onChange={e=>setOptions({...options,fill:e.target.checked})}/>补齐缺失引线</label>
      <label><input type="checkbox" checked={options.cards} onChange={e=>setOptions({...options,cards:e.target.checked})}/>同步设备监视图</label>
    </div>
    <div className="sc-primary-scroll">
      {!prepared.proposals.length && <p>没有需要写入的画面。</p>}
      {prepared.proposals.map(({scene,rowVersion,changes})=><div className="sc-station-row" key={scene.screenId}>
        <div className="sc-primary-actions">
          <label><input type="checkbox" aria-label={'同步 '+scene.name} checked={selected.has(scene.screenId)}
            onChange={e=>{
              const next=new Set(selected);
              if (e.target.checked) next.add(scene.screenId);else next.delete(scene.screenId);
              pick(next);locate(scene.screenId);
            }}/>
            <b>{scene.name}</b>
          </label>
          <button type="button" onClick={()=>locate(scene.screenId)}>查看画面</button>
          <span>版本 {rowVersion} · {changes.length} 项</span>
        </div>
        {changes.map((c,i)=><button key={i} type="button" className="sc-primary-change" onClick={()=>locate(scene.screenId,c.elementId)}>
          <strong data-warn={!!c.confirm}>{c.action}</strong>{c.detail}</button>)}
      </div>)}
      {prepared.errors.map((item,i)=><button key={i} type="button" className="sc-primary-change" onClick={()=>locate(item.screenId)}>
        <strong data-warn>未生成</strong>{name(item.screenId)}　{item.message}</button>)}
      {prepared.warnings.map((item,i)=><p key={i} className="sc-primary-warning">{name(item.screenId)}　{item.message}</p>)}
    </div>
    <div role="status">选中 {plan.updated.length} / {prepared.proposals.length} 张　同步后错误 {countErrors(plan.report)} 项
      {plan.joint?'　将同时保存设备目录':'　仅更新画面'}</div>
    {!!plan.blockers.length && <div role="alert">{plan.blockers.slice(0,2).join(' ')}</div>}
  </>;
}

export function StationDialog({screens,client,context,local,rowVersion,layers,dirty,onPending,onDone,onFailure,onClose,
    request:input}) {
  const [source,setSource]=useState(null),[stationId,select]=useState('');
  const [tab,show]=useState(input?1:0),[onlyErrors,setFilter]=useState(false);
  const [options,configure]=useState({fill:false,cards:input?.kind!=='standard'}),[checked,check]=useState(null);
  const [target,setTarget]=useState({id:local?.screenId}),[before,compare]=useState(false);
  const [approved,approve]=useState(null),[problem,fail]=useState(''),[busy,wait]=useState('读取完整画面列表…');
  const [operation,enter]=useState(()=>lastWiringBatch(context)),[receipt,setReceipt]=useState(null);
  const [retry,refresh]=useState(0),[revoked,block]=useState(false);
  const active=useRef(null),session=useRef(context),writing=useRef(false);
  session.current=context;
  const directory=source?.base.directory;
  const scenes=useMemo(()=>sheetMap(source?.records || []),[source]);
  const prepared=useMemo(()=>{
    if (!source || !stationId) return null;
    try {return prepareStation(source,stationId,{...options,...input,local,layers});}
    catch (e) {return {error:e.message};}
  },[source,stationId,options,input,local,layers]);
  const selected=useMemo(()=>checked || (prepared?.standard ? new Set([prepared.required]) :
    prepared?.proposals ? allUpdates(prepared) : new Set()),[checked,prepared]);
  const plan=useMemo(()=>{
    if (!prepared || prepared.error) return null;
    try {return selectStation(prepared,selected);}
    catch (e) {return {error:e.message};}
  },[prepared,selected]);
  const name=id=>scenes.get(id)?.name || id || '全站';
  function locate(id,elementId) {
    if (!id) return;
    setTarget({id,elementId});compare(false);
  }
  function reset() {check(null);approve(null);setReceipt(null);fail('');compare(false);}
  function abandon() {if (!writing.current) onClose();}
  useEffect(()=>{
    const controller=active.current=new AbortController(), {signal}=controller;
    wait('正在读取全站画面和设备目录…');reset();setSource(null);
    const timeout=setTimeout(()=>{controller.abort();fail('全站校验读取超时，未使用部分数据。');wait('');},60000);
    const off=subscribeAuthorityInvalidation(()=>{
      block(true);active.current?.abort();setSource(null);setReceipt(null);approve(null);wait('');
      fail('授权发生变化，请关闭并重新读取工程草稿。');
    });
    loadStationSnapshot({screens,client,signal,screenId:local?.screenId,rowVersion,base:input?.base,local,
      progress:(n,total)=>wait(n===total?'正在核对全站设备点位…':'正在读取画面 '+n+' / '+total)})
      .then(result=>{
        if (signal.aborted) return;
        const d=result.base.directory;
        const eq=local?.elements.find(e=>e.equipmentId);
        const node=local?.elements.find(e=>e.primaryRef?.role==='node');
        select(input?.stationId || d.equipment.find(e=>e.equipmentId===eq?.equipmentId)?.stationId ||
          d.primaryWiring?.nodes.find(n=>n.nodeId===node?.primaryRef.nodeId)?.stationId || d.stations[0]?.stationId || '');
        setSource(result);wait('');
      }).catch(e=>{
        if (signal.aborted) return;
        controller.abort();fail(e.status===403?'没有完整的画面、目录或点位读取权限，无法校验全站。':e.message);wait('');
        if (e.status===401) session.current.onSessionExpired?.();
      }).finally(()=>{clearTimeout(timeout);if (active.current===controller) active.current=null;});
    return ()=>{off();clearTimeout(timeout);controller.abort();active.current?.abort();};
  },[screens,client,local,rowVersion,input,retry]);

  const rollback=tab===3;
  const approval=rollback?receipt:plan;
  const disabled=busy || revoked || !source || !stationId ||
    (rollback ? !receipt || dirty : tab===2 ? !plan?.ready : !plan || plan.error) ||
    tab>=2 && (!approval || approved!==approval);
  const action=busy?'请稍候…':tab===0?'查看变更影响':tab===1?'预览批量同步':rollback?'回滚联合批次':
    plan?.joint?'联合保存图模':'批量保存画面';
  async function execute(readOnly=false) {
    if (active.current || busy || revoked || !source || !readOnly && disabled) return;
    if (!readOnly && tab<2) {show(tab+1);return;}
    const controller=active.current=new AbortController(), {signal}=controller;
    const timeout=setTimeout(()=>controller.abort(),60000);
    writing.current=!readOnly;
    wait(readOnly?'正在核查原操作…':'正在提交并读回草稿…');fail('');approve(null);
    try {
      if (readOnly) {
        const result=await readRollback(screens,source,operation.trim(),signal);
        setReceipt(result);locate(result.screens[0].screenId);
      } else {
        const result=await commitStation({screens,client,context,source,plan,
          rollbackId:rollback ? receipt.operationId : '',onPending,signal});
        signal.throwIfAborted();
        onDone(result);
      }
    } catch (e) {
      const pending=readScreenBatch(context);
      if (!readOnly && (pending || e.committed)) {onFailure(e,pending);return;}
      if ([401,403].includes(e.status)) {
        block(true);setSource(null);setReceipt(null);
        if (e.status===401) session.current.onSessionExpired?.();
      }
      if (rollback) setReceipt(null);
      fail(signal.aborted ? '本次操作已中断，请重新核对。' : e.message);
    } finally {clearTimeout(timeout);active.current=null;writing.current=false;wait('');}
  }
  const current=scenes.get(target.id);
  const next=tab!==0 && !rollback && plan?.proposed?.get(target.id);
  const preview=before || !next ? current : next;
  const fault=problem || prepared?.error || plan?.error;
  return <EditorDialog title="全站图模校验与同步" description="按同一工程修订核对全部画面。保存只更新草稿，未选画面保持原样。"
    onClose={abandon} onSubmit={()=>execute()} disabled={!!disabled} action={action}>
    <div className="sc-primary-wiring">
      {fault && <div role="alert" className="sc-primary-actions">{fault}
        {!revoked && !input && <button type="button" disabled={!!busy} onClick={()=>refresh(v=>v+1)}>重新校验</button>}</div>}
      {!directory ? busy && <p role="status">{busy}</p> : !stationId ? <p>设备目录中尚未建立站点。</p> :
        <fieldset disabled={!!busy} className="sc-primary-content">
          <div className="sc-primary-actions">
            <label>站点<select aria-label="全站校验站点" disabled={!!input || rollback}
              value={stationId} onChange={e=>{select(e.target.value);reset();show(0);}}>
              {directory.stations.map(s=><option key={s.stationId} value={s.stationId}>{s.name}</option>)}
            </select></label>
            {tabs.map((name,i)=><button type="button" key={name} aria-pressed={tab===i}
              disabled={i===3 && (!!input || dirty)} title={i===3?'请从无未保存编辑的全站校验窗口核查原操作':''}
              onClick={()=>{show(i);approve(null);compare(false);setReceipt(null);fail('');}}>{name}</button>)}
            <span>{source.records.length} 张画面　修订版本 {source.page.revisionRowVersion}　目录版本 {source.base.rowVersion}</span>
          </div>
          {busy && <p role="status">{busy}</p>}
          <div className="sc-station-review">
            <div className="sc-primary-canvas">
              <div className="sc-primary-actions">
                <select aria-label="查看站内画面" value={target.id || ''} onChange={e=>locate(e.target.value)}>
                  {!current && <option value="">选择画面</option>}
                  {source.records.map(({scene})=><option key={scene.screenId} value={scene.screenId}>{scene.name}</option>)}
                </select>
                {next ? <><button type="button" aria-pressed={before} onClick={()=>compare(true)}>保存前</button>
                  <button type="button" aria-pressed={!before} onClick={()=>compare(false)}>同步后</button></> : <span>当前草稿</span>}
              </div>
              <div className="sc-primary-paper">{preview && <SceneSvg scene={preview} hideNavigation
                selection={target.elementId && preview.elements.some(e=>e.id===target.elementId)?[target.elementId]:[]}/>}</div>
            </div>
            <section className="sc-primary-column">
              {rollback ? <>
                <header><strong>按原操作号核查联合批次</strong></header>
                <div className="sc-primary-actions">
                  <input aria-label="原联合操作号" type="search" maxLength={64} placeholder="输入原联合操作号" value={operation}
                    onChange={e=>{enter(e.target.value);setReceipt(null);approve(null);fail('');}}/>
                  <button type="button" disabled={!operation.trim()} onClick={()=>execute(true)}>核查联合批次</button>
                </div>
                <div className="sc-primary-scroll">
                  {receipt ? <>
                    {receipt.createdScreens?<p className="sc-primary-warning">将移除本批次新建的以下 {receipt.screens.length} 张画面并恢复原目录，其他画面保留。</p>:
                      <p>将一并恢复本批次保存前的设备目录和以下 {receipt.screens.length} 张画面。恢复后各版本继续递增。</p>}
                    {receipt.screens.map(s=><button key={s.screenId} type="button" className="sc-primary-change"
                      onClick={()=>locate(s.screenId)}><strong>版本 {s.rowVersion}</strong>{name(s.screenId)}</button>)}
                  </> : <p>仅原操作者可回滚未发生后续变更的联合批次。回滚前会重新核验版本与引用。</p>}
                </div>
              </> : plan && !plan.error && <>
                {tab===0 && <Results report={prepared.original} {...{onlyErrors,setFilter,name,locate}}/>}
                {tab===1 && <Impacts {...{plan,name,locate}}/>}
                {tab===2 && <Choices {...{prepared,plan,selected,options,locate,name}}
                  pick={v=>{check(v);approve(null);}} setOptions={v=>{configure(v);reset();}}/>}
              </>}
              {tab>=2 && (rollback ? receipt : plan?.ready) && <label className="sc-station-confirm">
                <input type="checkbox" aria-label={rollback?'确认联合回滚':'确认批量同步'}
                  checked={approved===approval} onChange={e=>approve(e.target.checked ? approval : null)}/>
                {rollback?receipt.createdScreens?'确认移除本批次新建画面并恢复原目录':'确认恢复原批次保存前的目录和画面内容':plan.joint?
                  '已核对接线变更，确认在同一事务中保存目录与所选画面':'已核对所选画面及接线变更，确认批量保存'}
              </label>}
            </section>
          </div>
        </fieldset>}
    </div>
  </EditorDialog>;
}
