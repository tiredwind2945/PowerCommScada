import React,{useEffect,useMemo,useState} from 'react';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
import {buildPowerNetwork} from './power-network.mjs';
import {adjustable,analyzePower,traceSupply} from './power-analysis.mjs';
import './live-power-trace.css';

const terminalLabel=(item,n)=>item.kind==='busbar'?'整段母线':'端子 '+n;

function prepare(documents) {
  try {
    // Published access grants individual drawings, never an implicit station
    // catalogue. In particular equipment IDs alone cannot connect two sheets.
    const network=buildPowerNetwork(documents);
    const controls=network.items.filter(adjustable);
    return {network,controls,names:new Map(documents.map(({scene})=>[scene.screenId,scene.name]))};
  } catch {
    return null;
  }
}

// Reuse the topology overlay's quality, freshness and switch semantics. A
// measurement delta which doesn't change a contact needn't rerun the search.
function positions(prepared,topology) {
  return prepared?.controls.map(item=>{
    const at=item.locations[0];
    const mode=at && topology.screens.get(at.screenId)?.get(at.elementId)?.contact;
    return mode==='on'?'1':mode==='off'?'0':'?';
  }).join('');
}

function analyze(prepared,values) {
  if (!prepared) return null;
  try {
    const states=new Map(prepared.controls.map((item,i)=>[item.key,values[i]==='1'?'on':values[i]==='0'?'off':'unknown']));
    return analyzePower(prepared.network,states);
  } catch {
    return null;
  }
}

function Route({path,report,screenId,names,viewport}) {
  const [limit,more]=useState(40);
  const [hidden,notice]=useState(false);
  function locate(elementId) {
    const canvas=viewport.current;
    const target=canvas?.querySelector(':scope > .sc-scene > [data-element-id="'+CSS.escape(elementId)+'"]');
    notice(!target);
    if (!target) return;
    const a=target.getBoundingClientRect(),b=canvas.getBoundingClientRect();
    canvas.scrollBy(a.left+a.width/2-b.left-b.width/2,a.top+a.height/2-b.top-b.height/2);
    // Focusing a local symbol leaves the trace destination unchanged. Never
    // activate a symbol's navigation action or open a remote document.
    target.focus({preventScroll:true});
  }
  return <>
    <strong data-possible={path.possible}>{path.possible?'可能路径 · 状态待确认':'推定供电路径'}</strong>
    {hidden && <p>该图元当前未显示。</p>}
    <ol>
      {path.steps.slice(0,limit).map(({item,pin,exit},index)=>{
        const {screenId:id,elementId}=item.locations[0];
        const last=path.steps[index-1]?.item.locations[0];
        const pending=report.entries.get(item.key)?.contact==='unknown';
        const caption=<>{item.label}{pending?' · 待确认':''}<small>{exit===undefined?terminalLabel(item,pin):'T'+pin+' → T'+exit}</small></>;
        return <li key={index} data-pending={pending}>
          {id!==last?.screenId && <div>{names.get(id)}</div>}
          {id===screenId ? <button type="button" title="在本图定位" onClick={()=>locate(elementId)}>{caption}</button>
            : <span>{caption}</span>}
        </li>;
      })}
    </ol>
    {path.steps.length>limit && <button type="button" onClick={()=>more(limit+40)}>继续显示路径</button>}
  </>;
}

function Paths({documents,topology,elementId,viewport}) {
  const [desired,pick]=useState(null),[source,choose]=useState('');
  const screenId=documents[0].scene.screenId;
  const prepared=useMemo(()=>prepare(documents),[documents]);
  const values=positions(prepared,topology);
  const report=useMemo(()=>analyze(prepared,values),[prepared,values]);
  const item=useMemo(()=>prepared?.network.items.find(i=>i.locations.some(l=>l.screenId===screenId && l.elementId===elementId)),
    [prepared,screenId,elementId]);
  const pin=item?.pins.includes(desired)?desired:item?.sourcePin ?? item?.ratedPin ?? item?.pins[0];
  const trace=useMemo(()=>report && item && traceSupply(report,item.key,pin),[report,item,pin]);
  if (!trace) return <p>接线信息不完整，无法核对路径。</p>;
  const path=trace.paths.find(p=>p.source.key===source) || trace.paths[0];
  const risks=report.backfeeds.filter(r=>r.key===item.key && r.pin===pin);
  return <div role="region" aria-label="运行供电路径">
    {item.pins.length>1 && <label>追踪端子
      <select aria-label="追踪端子" value={pin} onChange={event=>{pick(Number(event.target.value));choose('');}}>
        {item.pins.map(n=><option key={n} value={n}>{terminalLabel(item,n)}</option>)}
      </select>
    </label>}
    {risks.map((r,i)=><p className="sc-energy-warning" key={i}>{r.possible?'待确认 · ':''}{r.message}</p>)}
    {trace.paths.length>1 && <label>供电来源
      <select aria-label="供电来源" value={path.source.key} onChange={event=>choose(event.target.value)}>
        {trace.paths.map(p=><option key={p.source.key} value={p.source.key}>
          {p.source.label} · {prepared.names.get(p.source.locations[0].screenId)}{p.possible?' · 待确认':''}
        </option>)}
      </select>
    </label>}
    {trace.total>trace.paths.length && <p>共 {trace.total} 个来源，显示前 {trace.paths.length} 个。</p>}
    {path ? <Route key={JSON.stringify([pin,path.source.key])} path={path} report={report} screenId={screenId}
      names={prepared.names} viewport={viewport}/> : <p>已同步画面内未找到供电路径，不能据此判定失电。</p>}
  </div>;
}

export function LivePowerTrace({documents,topology,elementId,viewport}) {
  const [expanded,show]=useState(false);
  useEffect(()=>subscribeAuthorityInvalidation(()=>show(false)),[]);
  return <div className="sc-power-trace">
    <button type="button" aria-expanded={expanded} onClick={()=>show(!expanded)}>供电路径追踪</button>
    {expanded && <Paths key={elementId} {...{documents,topology,elementId,viewport}}/>}
  </div>;
}
