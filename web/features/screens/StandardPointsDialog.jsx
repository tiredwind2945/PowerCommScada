import React,{memo,useEffect,useMemo,useState} from 'react';
import {EditorDialog} from './ComponentPanels.jsx';
import {SceneSvg} from './SceneSvg.jsx';
import {pointTargets,pointDefaults,pointScopes,pointRoles,pointStatuses,schemeMatches,readSchemePoints,
  restrictChoices,selectPoint,bulkPointChoices,withStandardPoints} from './standard-points.mjs';
import {pointSignature} from './standard-point-review.mjs';
import {pointTypes} from '../equipment/model.mjs';
import './standard-points.css';

const same=(o,c)=>c && c.pointId===o.pointId && c.nodeId===o.nodeId && c.slotId===o.slotId;
const matchOf=(row,choice)=>row.matchedOption || row.options.find(o=>same(o,choice)) ||
  (row.status!=='conflict' && row.options.length===1?row.options[0]:null);
const editable=row=>row.options.length && !['kept','missing','conflict'].includes(row.status);
const toggle=(previous,key)=>{
  const next=new Set(previous);
  if (next.has(key)) next.delete(key);
  else next.add(key);
  return next;
};

function Checks({legend,items,scope,value,onChange}) {
  return <div className="sc-sp-checks">
    <strong>{legend}</strong>
    {Object.entries(items).filter(([k])=>!scope || scope.has(k)).map(([key,name])=>
      <label key={key}><input type="checkbox" checked={value.has(key)} aria-label={legend+' '+name}
        onChange={()=>onChange(toggle(value,key))}/>{name}</label>)}
  </div>;
}

const Locator=memo(function Locator({scene,symbol}) {
  // Limit the detail pane to this device, its name and leads. Rendering the
  // adjacent column here can make a neighbour look like the selected target.
  const detail={...scene,elements:scene.elements.filter(e=>e.primaryRef && e.equipmentId===symbol.equipmentId)};
  return <div className="sc-sp-locator" aria-label="设备定位">
    <div style={{width:scene.width,height:scene.height,left:'calc(50% - '+(symbol.x+symbol.width/2)+'px)',
      top:'calc(50% - '+(symbol.y+symbol.height/2)+'px)'}}>
      <SceneSvg scene={detail} selection={[symbol.id]} hideNavigation/>
    </div>
  </div>;
});

function PointDetail({row,choice,scene,name,set}) {
  const item=matchOf(row,choice);
  const selected=item && choice;
  const contact=item && row.role==='position';
  function select(index) {
    const option=row.options[Number(index)];
    set(index===''?null:selectPoint(option));
  }
  const setting=patch=>set({...selectPoint(item),...choice,...patch});
  return <aside className="sc-sp-detail">
    <div>
      <strong>{row.title}　{pointRoles[row.role]}</strong>
      <p>{name}</p>
    </div>
    <Locator scene={scene} symbol={row.symbol}/>
    <div className="sc-sp-fields">
      <div className="sc-sp-reason" data-status={row.status}>{row.reason}</div>
      {row.matchedOption && <div className="sc-sp-source">{row.matchedOption.slotName}（{row.matchedOption.slotId}）
        <br/>{row.matchedOption.pointName} · {row.matchedOption.unit || pointTypes[row.matchedOption.type]}</div>}
      {editable(row)?<>
        {row.options.length>1 && <label>设备槽、测点与来源
          <select aria-label="测点与采集来源" title={item?.label} value={selected?String(row.options.indexOf(item)):''} onChange={e=>select(e.target.value)}>
            <option value="">请选择槽和采集来源</option>
            {row.options.map((o,i)=><option key={i} value={i}>{o.label}</option>)}
          </select>
        </label>}
        {item && <div className="sc-sp-source">{item.slotName}（{item.slotId}） · {pointTypes[item.type]}{item.unit?' · '+item.unit:''}
          <br/>{item.pointName} · {item.pointId} / {item.nodeId}</div>}
        {contact && (item.type==='enumeration'?<div className="sc-sp-codes">
          {['open','closed'].map((key,i)=><label key={key}>{i?'合位码':'分位码'}
            <input value={choice?.[key] || ''} maxLength={128} onChange={e=>setting({[key]:e.target.value})}/></label>)}
        </div>:<label>分合极性
          <select aria-label="当前开关分合极性" value={choice?.polarity || ''}
            onChange={e=>setting({polarity:e.target.value})}>
            <option value="">待确认</option>
            <option value="normal">{item.type==='double_point'?'off 分，on 合':'0 分，1 合'}</option>
            <option value="inverse">{item.type==='double_point'?'on 分，off 合':'1 分，0 合'}</option>
          </select>
        </label>)}
        {item && !contact && !choice && <button type="button" onClick={()=>set(selectPoint(item))}>采用此测点</button>}
      </>:null}
      {choice && <button type="button" onClick={()=>set(null)}>取消此项选择</button>}
    </div>
  </aside>;
}

function MatchTable({rows,choices,active,setActive,choose,devices}) {
  return <div className="sc-primary-scroll sc-sp-table">
    <table>
      <thead><tr><th>选用</th><th>间隔与设备</th><th>显示项</th><th>设备槽</th><th>测点与来源</th><th>匹配结果</th></tr></thead>
      <tbody>{rows.map(r=>{
        const choice=choices.get(r.key),option=matchOf(r,choice);
        const title=r.title+' '+pointRoles[r.role];
        const name=devices.get(r.equipmentId);
        const canUse=r.status==='unique' || r.status==='selected';
        return <tr key={r.key} data-active={r.key===active} onClick={()=>setActive(r.key)}>
          <td><input type="checkbox" aria-label={'选用 '+title} checked={r.status==='selected'} disabled={!canUse}
            onChange={e=>choose(r.key,e.target.checked && !choice?selectPoint(option):null)}/></td>
          <td><button type="button" aria-label={'核对 '+title} title={name} onClick={()=>setActive(r.key)}>
            {r.title}<small>{name}</small></button></td>
          <td>{pointRoles[r.role]}</td>
          <td title={option?.slotId}>{option?.slotName || (r.options.length?'待选择':'—')}</td>
          <td title={option?.label || r.reason}>{option?<>{option.pointName}<small>{option.pointId} / {option.nodeId}</small></>:
            r.status!=='conflict' && r.options.length?r.options.length+' 个候选':r.reason}</td>
          <td><span data-status={r.status} title={r.reason}>{pointStatuses[r.status]}</span></td>
        </tr>;
      })}</tbody>
    </table>
    {!rows.length && <p>没有符合当前范围或筛选条件的显示项。</p>}
  </div>;
}

export function StandardPointsDialog({result,prior,stationId,roles,layers,screens,page,context,onClose,onAccept}) {
  const targets=useMemo(()=>pointTargets(result),[result]);
  const scopes=useMemo(()=>new Set(targets.map(t=>t.scope)),[targets]);
  const [config,configure]=useState(()=>prior?.measurements.config || result.initialConfig || pointDefaults(targets));
  const [data,loaded]=useState(null),[retry,reload]=useState(0),[problem,fail]=useState('');
  const [search,query]=useState(''),[filter,narrow]=useState(''),[active,setActive]=useState('');
  const [polarity,confirm]=useState('');
  useEffect(()=>{
    const abort=new AbortController(),{signal}=abort;
    const timeout=setTimeout(()=>abort.abort(),30000);
    let disposed=false;
    loaded(null);fail('');
    readSchemePoints(screens,page,result,signal).then(points=>{
      signal.throwIfAborted();
      if (prior && [...prior.pointReview].some(([id,key])=>pointSignature(points.get(id))!==key)) {
        configure(c=>({...c,choices:new Map()}));
        fail('点位授权或来源已变化，请重新选择后预览。');
      }
      loaded(points);
    }).catch(e=>{
      if (disposed) return;
      if (e.status===401) context.onSessionExpired?.();
      fail(signal.aborted?'读取测点超时，请重试。':e.message);
    }).finally(()=>clearTimeout(timeout));
    return ()=>{disposed=true;clearTimeout(timeout);abort.abort();};
  },[screens,page,result,retry,prior,context.onSessionExpired]);
  const rows=useMemo(()=>data?schemeMatches(result,stationId,targets,config,data):[],[data,result,stationId,targets,config]);
  const {choices}=config;
  const visible=useMemo(()=>{
    const q=search.trim().toLowerCase();
    return rows.filter(row=>(!filter || row.status===filter ||
      filter==='pending' && !['kept','selected'].includes(row.status)) &&
      (!q || [row.title,pointRoles[row.role],roles.label.get(row.equipmentId),row.equipmentId,
        ...row.options.map(o=>o.slotId+' '+o.label)].join(' ').toLowerCase().includes(q)));
  },[rows,filter,search,roles]);
  const selected=rows.filter(r=>r.status==='selected').length,kept=rows.filter(r=>r.status==='kept').length;
  const unique=visible.filter(r=>r.status==='unique').length,positions=visible.filter(r=>r.autoPolarity).length;
  const incomplete=choices.size-selected;
  const current=visible.find(row=>row.key===active) || visible[0];
  function update(patch) {
    fail('');
    configure(restrictChoices(targets,{...config,...patch}));
  }
  function choose(key,value) {
    const next=new Map(choices);
    if (value) next.set(key,value);
    else next.delete(key);
    update({choices:next});
  }
  const batch=value=>{
    update({choices:bulkPointChoices(visible,choices,value)});
    confirm('');
  };
  function apply() {
    if (!data || incomplete) return;
    try {onAccept(withStandardPoints(result,stationId,config,data,layers));}
    catch(e) {fail(e.message);}
  }
  return <EditorDialog title="智能测点匹配" description="从本次间隔的设备槽读取授权点。只更新选中的显示项，保留已有绑定。"
    onClose={onClose} onSubmit={apply} disabled={!data || !rows.length || !!incomplete}
    action={selected?'预览量测布置':'返回接线预览'}>
    <div className="sc-primary-wiring sc-standard-points">
      <div className="sc-primary-content">
        {!data?<div className="sc-primary-actions">{problem?<><div role="alert">{problem}</div>
          <button type="button" onClick={()=>reload(v=>v+1)}>重新读取测点</button></>:<p role="status">正在读取授权测点…</p>}</div>:<>
          <div className="sc-sp-options">
            {!!result.requirements?.size && <label><input type="checkbox" checked={!!config.templateOnly}
              onChange={e=>update({templateOnly:e.target.checked})}/>仅模板需求</label>}
            <Checks legend="间隔范围" items={pointScopes} scope={scopes} value={config.scopes} onChange={scopes=>update({scopes})}/>
            <Checks legend="显示项目" items={pointRoles} value={config.roles} onChange={roles=>update({roles})}/>
          </div>
          <div className="sc-primary-actions sc-sp-tools">
            <input type="search" aria-label="筛选间隔或测点" placeholder="搜索间隔、设备、槽或点号" value={search}
              onChange={e=>query(e.target.value)}/>
            <select value={filter} aria-label="匹配结果" onChange={e=>narrow(e.target.value)}>
              <option value="">全部结果（{rows.length}）</option>
              <option value="pending">尚未采用（{rows.length-selected-kept}）</option>
              {Object.entries(pointStatuses).map(([key,label])=>
                <option key={key} value={key}>{label}（{rows.filter(r=>r.status===key).length}）</option>)}
            </select>
            <button type="button" disabled={!unique} onClick={()=>batch()}>采纳唯一匹配（{unique}）</button>
            <select aria-label="批量分合极性" value={polarity} disabled={!positions} onChange={e=>confirm(e.target.value)}>
              <option value="">选择分合极性</option>
              <option value="normal">0 / off 分，1 / on 合</option>
              <option value="inverse">1 / on 分，0 / off 合</option>
            </select>
            <button type="button" disabled={!positions || !polarity} onClick={()=>batch(polarity)}>确认位置（{positions}）</button>
            <button type="button" disabled={!choices.size} onClick={()=>update({choices:new Map()})}>清空选择</button>
          </div>
          <div className="sc-sp-body">
            <MatchTable rows={visible} choices={choices} active={current?.key} setActive={setActive} choose={choose} devices={roles.label}/>
            {current?<PointDetail row={current} choice={choices.get(current.key)} name={roles.label.get(current.equipmentId)}
              scene={current.sheet || result.scene} set={value=>choose(current.key,value)}/>:<aside className="sc-sp-detail">选择一行核对设备与来源。</aside>}
          </div>
          <div className="sc-primary-actions sc-sp-footer">
            <strong>已选用 {selected} / {rows.length}　已保留 {kept}　待处理 {rows.length-selected-kept}</strong>
            {problem?<div role="alert">{problem}</div>:incomplete?<div role="alert">还有 {incomplete} 项选择未完成，请确认分合含义或取消该项。</div>:
              <span>批量操作仅作用于筛选结果。取消勾选范围或显示项目会清除对应选择。</span>}
          </div>
        </>}
      </div>
    </div>
  </EditorDialog>;
}
