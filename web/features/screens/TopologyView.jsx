import React from 'react';
import {terminalPosition} from './drawicon-geometry.mjs';
import {portLabel, voltageLabel} from './electrical-model.mjs';
import './topology.css';

const styles = {
  live:{color:'#c8203a',label:'推定带电'},
  dead:{color:'#536983',label:'推定失电',dash:'8 4'},
  unknown:{color:'#b76b02',label:'未知',dash:'2 4'},
  mixed:{color:'#7846c8',label:'端子不同',dash:'7 3 2 3'}
};
const title = state => styles[state].label;

export function TopologyMark({element:e, crossing, result, transform}) {
  if (!result) return null;
  const {color,dash} = styles[result.state];
  const line = e.kind === 'wire' || e.kind === 'busbar';
  const stroke = Math.max(e.kind === 'busbar' ? 5 : 3,e.strokeWidth+1);
  return <g data-energy={result.state} pointerEvents="none" aria-label={title(result.state)}>
    {line ? <g transform={transform}>
      {crossing ? <path d={crossing.path} fill="none" stroke={color} strokeWidth={stroke} strokeLinecap="round" strokeDasharray={dash}/> :
      <polyline points={e.kind === 'wire' ? e.points.map(p => p.x+','+p.y).join(' ') : '0,'+e.height/2+' '+e.width+','+e.height/2}
        fill="none" stroke={color} strokeWidth={stroke} strokeLinejoin="round" strokeLinecap="round" strokeDasharray={dash}/>}
      {e.electrical && <circle cx={e.width/2} cy={e.height/2} r={6} stroke="#fff" strokeWidth="1.5" fill={color}/>}
    </g> : result.terminals.map(t => {
      const p = terminalPosition(e,t.number);
      if (!p) return null;
      return <circle key={t.number} data-energy-pin={t.number} cx={p.x} cy={p.y}
        r={e.kind === 'junction' ? 6 : 4} stroke="#fff" strokeWidth="1.4" fill={styles[t.state].color}/>;
    })}
  </g>;
}

export function EnergyLegend({report}) {
  return <div className="sc-energy-key" aria-label="带电状态图例">{Object.entries(styles).map(([key,item]) =>
    <span key={key}><svg width="22" height="8" aria-hidden="true"><path d="M0 4H22" strokeWidth="3" stroke={item.color} strokeDasharray={item.dash}/></svg>
      {item.label}{report && ' '+report.counts[key]}</span>)}</div>;
}

export function EnergyDetail({report,scene,element}) {
  const entry = report?.screens.get(scene.screenId)?.get(element?.id);
  if (!entry) return null;
  const issues = report.issues.filter(row => row.screenId === scene.screenId && row.elementId === element.id);
  return <div className="sc-energy-detail">
    <strong style={{color:styles[entry.state].color}}>{title(entry.state)}</strong>
    {element.electrical && <p>{voltageLabel(element.electrical.voltageV)} · {portLabel(element.electrical.terminal)}
      {element.electrical.role === 'port' && ' · 对端 '+element.linkScreenId}</p>}
    {entry.terminals.map(t => <div key={t.number}><span>{portLabel(t.number)}</span>
      <span style={{color:styles[t.state].color}}>{title(t.state)}</span></div>)}
    {entry.sources.length > 0 && <p>供电来源　{entry.sources.join('、')}</p>}
    {issues.map((row,i) => <p className="sc-energy-warning" key={i}>{row.message}</p>)}
  </div>;
}

export function EnergySummary({report,screenId,select}) {
  if (!report) return null;
  const issues = report.issues.filter(row => row.screenId === screenId);
  const conflict = report.issues.find(row => ['live-ground','voltage-conflict'].includes(row.code));
  return <div className="sc-energy-summary">
    <h3>拓扑分析</h3>
    <EnergyLegend report={report}/>
    <p>共 {report.screens.size} 张画面 · {report.islands} 个无源网络</p>
    {conflict && <p role="alert" className="sc-energy-warning">{conflict.screenId} · {conflict.message}</p>}
    <small>按接线和点值推算，仅供监视，不能代替现场验电。</small>
    {!!issues.length && <details><summary>本图诊断 · {issues.length}</summary>
      {issues.map((row,i) => <button type="button" key={i} onClick={() => select(row.elementId)}>{row.message}</button>)}
    </details>}
  </div>;
}
