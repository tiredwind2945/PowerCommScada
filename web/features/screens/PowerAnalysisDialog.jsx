import React,{useEffect,useMemo,useRef,useState} from 'react';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
import {EditorDialog} from './ComponentPanels.jsx';
import {SceneSvg} from './SceneSvg.jsx';
import {EnergyLegend} from './TopologyView.jsx';
import {loadStationSnapshot} from './station-data.mjs';
import {auditGraphRecords} from './graph-preflight.mjs';
import {buildPowerNetwork} from './power-network.mjs';
import {analyzePower,adjustable,compareSupply,traceSupply} from './power-analysis.mjs';
import './primary-wiring.css';
import './power-analysis.css';

const tabs=['工况设置','供电路径','孤岛分析','停电影响','反送电分析','全站校核'];
const energy={live:'推定带电',dead:'推定失电',unknown:'未知',mixed:'各端不同'};
const impactTypes={lost:'失电',partial:'部分失电',restored:'恢复供电',uncertain:'转为未知',resolved:'状态明确'};
const pinText=(item,number)=>item.kind==='busbar'?'母线':'T'+number;
const where=(item,sheets)=>sheets.get(item.locations[0]?.screenId)?.name || '仅模型';
const prefers=(item,view)=>item?.locations.find(p=>p.screenId===view) || item?.locations[0];

function Rows({items,empty,render}) {
  const [limit,expand]=useState(80);
  return <div className="sc-primary-scroll">
    {items.length?items.slice(0,limit).map((row,i)=><React.Fragment key={i}>{render(row,i)}</React.Fragment>):<p>{empty}</p>}
    {items.length>limit && <button type="button" onClick={()=>expand(limit+80)}>继续显示（余 {items.length-limit} 项）</button>}
  </div>;
}

function Conditions({items,base,trial,change,locate,sheets}) {
  const [query,search]=useState('');
  const needle=query.trim().toLowerCase();
  const matches=items.filter(i=>[i.label,where(i,sheets),i.equipmentId].join(' ').toLowerCase().includes(needle));
  function setting(item,simulation) {
    const source=item.sourcePin!==undefined;
    return <select aria-label={(simulation?'模拟 ':'基准 ')+item.label}
      value={simulation?trial.get(item.key)??'':base.get(item.key)??'unknown'}
      onChange={e=>change(item,simulation,e.target.value)}>
      {simulation && <option value="">沿用基准</option>}
      <option value="unknown">未知</option>
      <option value="on">{source?'供电':'合位'}</option>
      <option value="off">{source?'停供':'分位'}</option>
    </select>;
  }
  return <>
    <div className="sc-primary-actions">
      <strong>电源与开关 · {items.length}</strong>
      <input type="search" aria-label="搜索电源或开关" placeholder="按名称或画面查找" value={query} onChange={e=>search(e.target.value)}/>
    </div>
    <div className="sc-power-conditions"><strong>对象</strong><strong>基准工况</strong><strong>模拟变更</strong></div>
    <Rows items={matches} empty={items.length?'没有匹配的对象。':'请在画面的电气属性中设置电源，或在一次接线模型中添加开关。'}
      render={item=><div className="sc-power-conditions" data-edited={trial.has(item.key)}>
        <button type="button" title={item.label} onClick={()=>locate(item)}>
          {item.label}<small>{item.sourcePin!==undefined?'电源':item.earthSwitch?'接地开关':'开关'} · {where(item,sheets)}</small>
        </button>
        {setting(item,false)}{setting(item,true)}
      </div>}/>
    <span>先设置基准工况，再修改模拟列。未设置的状态保持未知。</span>
  </>;
}

function Paths({paths,total,route,choose,locate,sheets}) {
  return <>
    {paths.length>1 && <select aria-label="供电来源" value={paths.indexOf(route)} onChange={e=>choose(Number(e.target.value))}>
      {paths.map((p,i)=><option key={p.source.key} value={i}>{p.possible?'可能路径':'导通路径'} · {p.source.label} · {where(p.source,sheets)}</option>)}
    </select>}
    {route && <div className="sc-power-path sc-primary-column">
      <header><strong>{route.possible?'可能路径 · 含未知状态':'导通路径'}　{route.steps.length} 个对象</strong>
        <span>{total>paths.length?'共 '+total+' 路，列出前 '+paths.length+' 路':total+' 个可达电源'}</span></header>
      <Rows items={route.steps} render={({item,pin,exit},i)=>
        <button className="sc-primary-change" type="button" onClick={()=>locate(item)}>
          <strong>{i+1}</strong><span>{item.label}　{pinText(item,pin)}{exit!==undefined?' → '+pinText(item,exit):''}
            <small>{where(item,sheets)}{item.locations.length>1?' 等 '+item.locations.length+' 张图':''}</small>
          </span>
        </button>}/>
    </div>}
    {!route && <p>没有可达的已知或候选电源。请检查电源设置、开关位置和端子连接。</p>}
  </>;
}

function Trace({report,items,target,pin,select,trace,route,choose,locate,sheets,onRange}) {
  const [query,search]=useState('');
  const needle=query.trim().toLowerCase();
  const matches=items.filter(item=>item.kind!=='wire' && (!needle || (item.label+' '+where(item,sheets)).toLowerCase().includes(needle)));
  const options=matches.slice(0,500);
  if (target && !options.includes(target)) options.unshift(target);
  return <>
    <input type="search" value={query} placeholder="搜索设备、节点或所在画面" aria-label="搜索追踪对象" onChange={e=>search(e.target.value)}/>
    <div className="sc-primary-actions">
      <select aria-label="追踪对象" value={target?.key||''} onChange={e=>select(report.entries.get(e.target.value).item)}>
        {options.map(i=><option key={i.key} value={i.key}>{i.label} · {where(i,sheets)}</option>)}
      </select>
      {target && <select aria-label="追踪端子" value={pin} onChange={e=>select(target,Number(e.target.value))}>
        {target.pins.map(n=><option key={n} value={n}>{pinText(target,n)} · {energy[report.terminal(target.key,n).state]}</option>)}
      </select>}
    </div>
    {matches.length>500 && <span>已列出前 500 个对象，可继续搜索或直接点选图元。</span>}
    {!matches.length && <span>没有匹配的对象，保留当前追踪目标。</span>}
    {onRange && <button type="button" onClick={onRange}>查看该端子的连通范围</button>}
    <Paths {...trace} {...{route,choose,locate,sheets}}/>
  </>;
}

function Islands({report,selected,pick,locate}) {
  const {islands,supplied}=report;
  const groups=[...islands,...supplied],group=groups[selected]||groups[0];
  const lost=islands.filter(i=>i.type==='dead').length;
  return <>
    <header><strong>推定失电区域 {lost}　待核实区域 {islands.length-lost}</strong></header>
    <span>另有 {supplied.length} 个带电区段。待核实区域可能经未知开关与其他区域相连。</span>
    <Rows items={groups} empty="没有已接线的区域。" render={(row,i)=>
      <button type="button" className="sc-primary-change sc-power-island" aria-pressed={group===row}
        onClick={()=>{pick(i);locate(row.head.item);}}>
        <strong data-warn={row.type!=='supplied'}>{row.type==='supplied'?'带电区':'区域'} {i+1}</strong>
        <span>{row.head.item.label} · {row.reason}
          <small>边界开关　{row.boundary.map(i=>i.label).join('、')||'无'}</small>
        </span>
      </button>}/>
    {group && <>
      <strong>区域成员 · {group.items.length}　含边界端子与导线</strong>
      <Rows items={group.items} render={item=>
        <button type="button" className="sc-primary-change" onClick={()=>locate(item)}>
          {item.label}　{group.boundary.includes(item)?'边界开关':''}
        </button>}/>
    </>}
  </>;
}

function Impacts({impact,trial,locate,sheets}) {
  const [filter,set]=useState('');
  const {counts,changes}=impact;
  return <>
    <div className="sc-primary-actions">
      <strong>失电 {counts.lost}　部分失电 {counts.partial}　恢复 {counts.restored}</strong>
      <select aria-label="影响类别" value={filter} onChange={e=>set(e.target.value)}>
        <option value="">全部变化</option>
        {Object.entries(impactTypes).map(([key,title])=><option key={key} value={key}>{title} · {counts[key]}</option>)}
      </select>
    </div>
    <span>按设备和节点统计，不含导线。开关两侧分别判断。</span>
    <Rows items={changes.filter(c=>!filter || filter===c.type)}
      empty={trial.size?'当前范围没有供电状态变化。':'在工况设置的模拟列修改开关位置或电源状态，即可查看与基准的差异。'}
      render={({item,type,pins})=><button className="sc-primary-change sc-power-impact" type="button" onClick={()=>locate(item)}>
        <strong data-warn={['lost','partial','uncertain'].includes(type)}>{impactTypes[type]}</strong>
        <span>{item.label} · {where(item,sheets)}
          {pins.map(p=><small key={p.pin}>{pinText(item,p.pin)}　{energy[p.before]} → {energy[p.after]}</small>)}
        </span>
      </button>}/>
  </>;
}

function Backfeeds({report,select}) {
  return <>
    <strong>反送路径候选 · {report.backfeeds.length}</strong>
    <span>检查停供电源端和变压器低压侧向高压侧的通路。点选查看路径，不能据此确定实测功率方向。</span>
    <Rows items={report.backfeeds} empty="当前工况未识别到反送路径。请同时核对未知状态、未接线端子和绕组电压。"
      render={row=>{
        const {item}=report.entries.get(row.key);
        return <button type="button" className="sc-primary-change sc-power-backfeed" onClick={()=>select(item,row.pin,row)}>
          <strong data-warn>{row.possible?'可能反送':'存在通路'}</strong>
          <span>{item.label}<small>{row.message}</small></span>
        </button>;
      }}/>
  </>;
}

function Findings({report,sheets,stations,locate,jump,issues}) {
  const [station,scope]=useState(''),[severity,filter]=useState('');
  const matches=issues.filter(i=>(!station || i.stationId===station) && (!severity || severity===i.severity));
  return <>
    <div className="sc-primary-actions">
      <strong>校核结果 · {matches.length}</strong>
      <select aria-label="校核站点" value={station} onChange={e=>scope(e.target.value)}>
        <option value="">全部站点</option>
        {stations.map(s=><option key={s.stationId} value={s.stationId}>{s.name}</option>)}
      </select>
      <select aria-label="校核级别" value={severity} onChange={e=>filter(e.target.value)}>
        <option value="">全部级别</option>
        <option value="error">错误</option>
        <option value="warning">提示</option>
      </select>
    </div>
    <Rows items={matches} empty="当前筛选范围内未发现问题。" render={row=>{
      const item=report.entries.get(row.key)?.item;
      const title=item?.label || stations.find(s=>s.stationId===row.stationId)?.name || '工程';
      const sheet=sheets.get(row.screenId);
      return <button className="sc-primary-change sc-power-finding" type="button"
        disabled={!item && !sheet} onClick={()=>sheet?jump(row):locate(item)}>
        <strong data-warn={row.severity==='error'}>{row.severity==='error'?'错误':'提示'}</strong>
        <span>{title}{sheet?' · '+sheet.name:''}<small>{row.message}</small></span>
      </button>;
    }}/>
  </>;
}

function Study({snapshot,initial,selected}) {
  const {network,sheets,audit,stations,revision}=snapshot;
  const {items}=network;
  const controls=useMemo(()=>items.filter(adjustable),[items]);
  const [tab,show]=useState(0),[base,setBase]=useState(new Map()),[trial,setTrial]=useState(new Map());
  const [view,display]=useState(initial),[active,focus]=useState(selected),[before,compare]=useState(false);
  const [modelOnly,inspect]=useState(null);
  const [island,pick]=useState(0),[index,choose]=useState(0);
  const [target,track]=useState(()=>items.find(i=>i.locations.some(l=>l.screenId===initial && l.elementId===selected)) ||
    items.find(i=>i.kind==='motor') || controls[0] || items[0]);
  const [pin,terminal]=useState(target?.sourcePin??target?.pins[0]);
  const [reverse,restrict]=useState(null);
  const original=useMemo(()=>analyzePower(network,base),[network,base]);
  const report=useMemo(()=>trial.size?analyzePower(network,new Map([...base,...trial])):original,[original,trial,base,network]);
  const impact=useMemo(()=>compareSupply(original,report),[original,report]);
  const trace=useMemo(()=>tab===1 && target ? traceSupply(report,target.key,pin,reverse) : {paths:[],total:0},[report,tab,target,pin,reverse]);
  const route=trace.paths[index]||trace.paths[0];
  const scene=sheets.get(view);
  const results=before?original:report;
  const issues=useMemo(()=>[...report.issues,...audit.issues].sort((a,b)=>Number(b.severity==='error')-Number(a.severity==='error')),[report,audit]);
  const errors=issues.filter(i=>i.severity==='error').length;
  const zones=[...report.islands,...report.supplied];
  const selectedGroup=zones[island]||zones[0];
  const range=tab===1 && target ? zones.findIndex(z=>z.members.includes(report.terminal(target.key,pin))) : -1;
  const highlights=tab===1?route?.steps.map(s=>s.item):tab===2?selectedGroup?.items:
    tab===3?impact.changes.map(i=>i.item):tab===4?report.backfeeds.map(r=>report.entries.get(r.key).item):null;
  const powerFocus=new Set(highlights?.flatMap(i=>i.locations.filter(l=>l.screenId===view).map(l=>l.elementId)));
  const sheetItems=useMemo(()=>{
    const map=new Map();
    for (const item of items) for (const loc of item.locations) if (loc.screenId===view) map.set(loc.elementId,item);
    return map;
  },[view,items]);
  const current=modelOnly || sheetItems.get(active);
  function jump(loc) {inspect(null);display(loc.screenId);focus(loc.elementId);}
  function locate(item) {
    const loc=prefers(item,view);
    if (loc) jump(loc);
    else {focus('');inspect(item);}
  }
  function select(item,n=item.sourcePin??item.pins[0],risk=null) {
    restrict(risk);track(item);terminal(n);choose(0);locate(item);show(1);compare(false);
  }
  function switchTab(next) {
    if (next===1 && target) locate(target);
    if (next===2 && selectedGroup) locate(selectedGroup.head.item);
    show(next);compare(false);
  }
  function reset() {restrict(null);setTrial(new Map());pick(0);choose(0);compare(false);}
  function change(item,simulation,value) {
    const next=new Map(simulation?trial:base);
    if (value) next.set(item.key,value);else next.delete(item.key);
    if (simulation) setTrial(next);else setBase(next);
    restrict(null);pick(0);choose(0);compare(false);locate(item);
  }
  return <>
    <div className="sc-primary-actions sc-power-tabs">
      {tabs.map((name,i)=><button key={name} type="button" aria-pressed={tab===i}
        onClick={()=>switchTab(i)}>{name}</button>)}
      <button type="button" disabled={!trial.size} onClick={reset}>清空试算</button>
      <span>草稿版本 {revision}　{stations.length} 站 · {sheets.size} 张接线图{network.skipped?' · 排除 '+network.skipped+' 张集电专图':''}</span>
    </div>
    <div className="sc-power-summary">
      <span>模拟变更 <b>{trial.size}</b></span>
      <span>失电区域 <b>{report.islands.filter(g=>g.type==='dead').length}</b></span>
      <span>反送候选 <b>{report.backfeeds.length}</b></span>
      <span>校核错误 <b data-warn={!!errors}>{errors}</b></span>
      <span>提示 <b>{issues.length-errors}</b></span>
    </div>
    <div className="sc-power-layout">
      <section className="sc-primary-canvas">
        <div className="sc-primary-actions">
          <select aria-label="分析画面" value={view} onChange={e=>jump({screenId:e.target.value})}>
            {[...sheets].map(([id,s])=><option key={id} value={id}>{s.name}</option>)}
          </select>
          {tab===3 && <button type="button" aria-pressed={before} onClick={()=>compare(!before)}>{before?'看模拟图':'看基准图'}</button>}
          <span>{before || !trial.size?'基准工况':'模拟工况'}</span>
        </div>
        <div className="sc-primary-paper">
          {scene && <SceneSvg scene={scene} panels={{topology:results,simulating:true,powerFocus}}
            hideNavigation selection={active?[active]:[]}
            isElementInteractive={e=>sheetItems.has(e.id)}
            onElementActivate={(_,e)=>select(sheetItems.get(e.id))}/>}
        </div>
        <EnergyLegend/>
        <div className="sc-power-selection">{current?
          <><strong>{current.label}{modelOnly?'（仅模型，未上图）':''}</strong>　{results.entries.get(current.key).terminals.map(t=>
            pinText(current,t.pin)+' '+energy[t.state]).join('　')}</>:'点击图中的设备、导线或节点追踪供电路径。'}</div>
      </section>
      <section className="sc-primary-column sc-power-results">
        {tab===0 && <Conditions items={controls} {...{base,trial,change,locate,sheets}}/>}
        {tab===1 && reverse && <div className="sc-primary-actions"><strong>反送路径</strong>
          <button type="button" onClick={()=>restrict(null)}>显示全部供电来源</button></div>}
        {tab===1 && <Trace {...{report,items,target,pin,select,trace,route,choose,locate,sheets}}
          onRange={range<0?null:()=>{pick(range);locate(target);show(2);}}/>}
        {tab===2 && <Islands selected={island} {...{report,pick,locate}}/>}
        {tab===3 && <Impacts {...{impact,trial,locate,sheets}}/>}
        {tab===4 && <Backfeeds {...{report,select}}/>}
        {tab===5 && <Findings {...{report,sheets,stations,locate,jump,issues}}/>}
      </section>
    </div>
  </>;
}

export function PowerAnalysisDialog({screens,client,local,rowVersion,context,selected,onClose}) {
  const [snapshot,save]=useState(null),[error,fail]=useState(''),[progress,status]=useState('正在读取全站画面与设备目录…');
  const session=useRef(context);
  session.current=context;
  useEffect(()=>{
    const controller=new AbortController(),{signal}=controller;
    function stop(message) {controller.abort();save(null);fail(message);}
    const off=subscribeAuthorityInvalidation(()=>stop('授权已变化，请关闭并重新读取工程。'));
    const timer=setTimeout(()=>stop('读取超时，未使用部分画面进行推算。'),60000);
    async function read() {
      const source=await loadStationSnapshot({screens,client,signal,screenId:local.screenId,rowVersion,
        progress:(n,total)=>status(n===total?'正在核对设备、点位与接线…':'正在读取画面 '+n+' / '+total)});
      const {directory}=source.base;
      const records=source.records.map(r=>({...r,screenId:r.scene.screenId}));
      const network=buildPowerNetwork(records,directory);
      const audit=await auditGraphRecords(records,directory,source.points,signal);
      signal.throwIfAborted();
      // Some audit findings carry a drawing location instead of a station.
      const byLocation=new Map(),byOwner=new Map(directory.equipment.map(d=>[d.equipmentId,d.stationId]));
      for (const item of network.items) for (const loc of item.locations)
        byLocation.set(loc.screenId+'/'+loc.elementId,item);
      const sheets=new Map(records.filter(r=>!r.scene.collector).map(r=>[r.screenId,r.scene]));
      if (!sheets.has(local.screenId)) throw Error('当前画面不在这次校核范围内。');
      for (const issue of audit.issues) {
        const item=byLocation.get(issue.screenId+'/'+issue.elementId);
        issue.stationId??=item?.stationId || byOwner.get(issue.equipmentId) || sheets.get(issue.screenId)?.cadBackground?.stationId;
        issue.key??=item?.key;
      }
      save({network,sheets,audit,stations:directory.stations,revision:source.page.revisionRowVersion});
    }
    read().catch(e=>{
      if (signal.aborted) return;
      stop(e.status===403?'未取得完整的画面、目录或点位权限，无法校核全站。':e.message);
      if (e.status===401) session.current.onSessionExpired?.();
    }).finally(()=>clearTimeout(timer));
    return ()=>{off();controller.abort();clearTimeout(timer);};
  },[screens,client,local,rowVersion]);
  return <EditorDialog title="全站电气分析" description="按已保存的草稿接线进行本地试算。结果仅供校核，不代表现场状态，不会写入草稿或下发命令。"
    action="结束试算" onSubmit={onClose} onClose={onClose}>
    <div className="sc-primary-wiring sc-power-study">
      <div className="sc-primary-content">
        {error?<p role="alert">{error}</p>:!snapshot?<p role="status">{progress}</p>:
          <Study snapshot={snapshot} initial={local.screenId} selected={selected}/>}
      </div>
    </div>
  </EditorDialog>;
}
