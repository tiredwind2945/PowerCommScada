import React, {useEffect, useRef, useState} from 'react';
import {formatBeijingPointTime} from '../data/model.mjs';
import {alarmSeverities} from './scene-composition.mjs';
import {panelKey, watchPanelData} from './panel-data.mjs';

const empty = new Map();
export function usePanelData(documents, enabled, onExpired) {
  const callback = useRef(onExpired);
  callback.current = onExpired;
  const [snapshot, setSnapshot] = useState(null);
  useEffect(() => {
    setSnapshot(null);
    if (!enabled || !documents?.length) return;
    return watchPanelData(documents, values => setSnapshot({documents, values}), () => callback.current?.());
  }, [documents,enabled]);
  // A new authorization/revision must never render values from a previous effect.
  return enabled ? snapshot?.documents === documents ? snapshot.values : empty : null;
}

const ink = '#213a5b', muted = '#536b86', line = '#dce6f0', blue = '#1867c4', amber = '#a45308';
const levels = {critical:'#b42318', major:'#b54c08', warning:'#905b00', information:blue};
const clock = t => formatBeijingPointTime(t).slice(11,16);
const windowName = minutes => minutes === 15 ? '15 分钟' : minutes / 60 + ' 小时';

function Caption({value, width, size = 12, color = muted, title, ...props}) {
  const text = String(value ?? '');
  let units = 0, shown = '';
  for (const c of text) {
    units += c.charCodeAt(0) < 128 ? 0.63 : 1;
    if (units * size > width) {shown = Array.from(shown).slice(0,-1).join('') + '…'; break;}
    shown += c;
  }
  return <text dominantBaseline="middle" fontSize={size} fill={color} {...props}>
    <title>{title || text}</title>{shown}
  </text>;
}

function Trend({element, result, w, h}) {
  const {binding} = element;
  const left = Math.min(92, Math.max(52, w * .15)), right = w - 20;
  const top = 62, bottom = h - 45;
  const x = p => left + (p.x - 48) / 544 * (right - left);
  const y = p => top + (p.y - 16) / 160 * (bottom - top);
  const last = result.paths.at(-1).at(-1);
  const warnings = [result.partial && '部分已清理', result.missing > 0 && '有缺测', result.rejected.length > 0 && '已断开异常样本'].filter(Boolean);
  const unit = binding.unit ? ' ' + binding.unit : '';
  return <>
    <Caption x={14} y={42} width={w * .44} value={binding.nodeId + ' / ' + binding.pointId} />
    <Caption x={w-14} y={42} textAnchor="end" width={w * .46} color={blue} fontWeight={600}
      value={'末个有效值 ' + result.lastValue + unit} title={last.label}/>
    {[0,.5,1].map(t => <line key={t} x1={left} x2={right} y1={top+t*(bottom-top)} y2={top+t*(bottom-top)}
      stroke={line} strokeDasharray={t === .5 ? '4 4' : undefined}/>)}
    <Caption x={left-7} y={top} width={left-10} value={result.maximum} textAnchor="end"/>
    <Caption x={left-7} y={bottom} width={left-10} value={result.minimum} textAnchor="end"/>
    {result.paths.map((run,i) => <g key={i} data-history-segment={i}>
      {run.length > 1 && <polyline points={run.map(p => x(p) + ',' + y(p)).join(' ')}
        fill="none" stroke={blue} strokeWidth={2.1} strokeLinejoin="round"/>}
      {run.map((p,j) => <circle key={j} cx={x(p)} cy={y(p)} r={p === last || run.length === 1 ? 3 : 1.1}
        fill={blue}><title>{p.label}</title></circle>)}
    </g>)}
    {result.rejected.map((p,i) => {
      const seconds = Number(p.time.seconds) - Number(result.from.seconds) + p.time.nanos / 1e9;
      const pos = left + seconds / (element.panel.minutes * 60) * (right - left);
      return <line key={i} x1={pos} x2={pos} y1={top} y2={bottom} stroke={amber} strokeDasharray="2 3">
        <title>{formatBeijingPointTime(p.time) + ' · ' + p.value + ' · ' + p.quality}</title>
      </line>;
    })}
    <Caption x={left} y={bottom+13} width={80} value={clock(result.from)} title={formatBeijingPointTime(result.from)}/>
    <Caption x={right} y={bottom+13} width={80} textAnchor="end" value={clock(result.through)} title={formatBeijingPointTime(result.through)}/>
    <Caption x={14} y={h-12} width={w-28} color={warnings.length ? amber : muted} size={11}
      value={['接收时间 UTC+8', ...warnings].join(' · ')}/>
  </>;
}

function AlarmRows({result, panel, w, h}) {
  const spacing = Math.min(44,(h-82)/panel.rows), size = Math.min(13, spacing*.58);
  const xs = [14, w*.18, w*.49, w*.77];
  const widths = [xs[1]-22,xs[2]-xs[1]-8,xs[3]-xs[2]-8,w-xs[3]-10];
  return <>
    <rect x={1} y={35} width={w-2} height={24} fill="#f2f6fb"/>
    {['等级','规则','告警条件','状态'].map((v,i) => <Caption key={v} x={xs[i]} y={47} value={v} width={widths[i]} size={11}/>)}
    {result.rows.map((item,i) => {
      const y = 59 + (i+.5)*spacing;
      const status = [...item.flags, item.acknowledged ? '已确认' : '未确认'].join(' · ');
      return <g key={item.ruleId} data-alarm-severity={item.severity || 'unclassified'}>
        <line x1={10} x2={w-10} y1={y+spacing/2} y2={y+spacing/2} stroke={line}/>
        <Caption x={xs[0]} y={y} size={size} width={widths[0]} color={levels[item.severity]} fontWeight={600} value={item.level}/>
        <Caption x={xs[1]} y={y} size={size} width={widths[1]} color={ink} value={item.ruleId}
          title={item.ruleId + ' · ' + item.node + ' / ' + item.pointId + ' · ' + item.occurrenceId}/>
        <Caption x={xs[2]} y={y} size={size} width={widths[2]} value={item.condition}
          title={[item.condition,item.evidence].filter(Boolean).join(' · ')}/>
        <Caption x={xs[3]} y={y} size={size} width={widths[3]} color={item.flags.length ? amber : item.acknowledged ? muted : blue} value={status}/>
      </g>;
    })}
    <Caption x={14} y={h-12} width={w-28} size={11} color={result.uncertain ? amber : muted}
      value={'活动告警 ' + result.total + ' 条' + (result.total > panel.rows ? ' · 仅显示前 ' + panel.rows + ' 条' : '')
        + (result.uncertain ? ' · 待核实规则 ' + result.uncertain + ' 条' : '')}/>
  </>;
}

export function DataPanel({element, scene, data}) {
  const {panel, text, width, height} = element;
  const history = panel.type === 'history';
  const result = history && !element.binding ? {status:'unbound',message:'未绑定历史点位'}
    : data === undefined ? {status:'preview',message:'运行时读取授权数据'}
    : data === null ? {status:'paused',message:'已暂停，等待重新同步'}
    : data.get(panelKey(scene,element)) || {status:'loading',message:'读取中…'};
  const filter = history ? '近 ' + windowName(panel.minutes) :
    alarmSeverities[panel.severity] + (panel.unconfirmed ? ' · 未确认' : '');
  const name = text || (history ? '历史趋势' : '活动告警');
  const w = Math.max(340,width), h = Math.max(history ? 165 : 82 + panel.rows*20,height);
  const message = (result.message || '') + (result.partial ? ' · 部分已清理' : '');
  return <svg width={width} height={height} viewBox={'0 0 ' + w + ' ' + h} preserveAspectRatio="none"
    aria-label={name} data-panel-kind={panel.type} data-panel-state={result.status} style={{fontVariantNumeric:'tabular-nums'}}>
    <rect x={.5} y={.5} width={w-1} height={h-1} rx={6} fill="#fff" stroke="#cbd8e8"/>
    <rect x={14} y={11} width={3} height={14} rx={1.5} fill={blue}/>
    <Caption x={24} y={18} size={14} fontWeight={600} value={name} width={w-172} color={ink}/>
    <Caption x={w-14} y={18} width={140} textAnchor="end" value={filter}/>
    <line x1={1} y1={34} x2={w-1} y2={34} stroke={line}/>
    {history && element.binding && result.status !== 'ready' &&
      <Caption x={14} y={50} width={w-28} value={element.binding.nodeId + ' / ' + element.binding.pointId}/>}
    {result.status !== 'ready' ? <Caption x={w/2} y={(h+34)/2} textAnchor="middle" width={w-28}
      value={message} color={result.status === 'error' || result.uncertain ? amber : muted}/>
      : history ? <Trend element={element} result={result} w={w} h={h}/> : <AlarmRows result={result} panel={panel} w={w} h={h}/>}
  </svg>;
}
