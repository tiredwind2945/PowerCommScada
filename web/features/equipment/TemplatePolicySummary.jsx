import React from 'react';
import {conditionNames,severityNames,numericKind} from '../alarms/model.mjs';
export function HistorySummary({policy}){return policy?<dl className="pc-policy-summary"><dt>记录条件</dt><dd>{[policy.onValueChange&&'值变化',policy.onQualityChange&&'品质变化'].filter(Boolean).join('、')||'按间隔判定'}</dd><dt>周期 / 最长间隔</dt><dd>{policy.periodicMillis??'未设'} / {policy.maximumGapMillis??'未设'} 毫秒</dd><dt>死区 / 输入</dt><dd>{policy.floatDeadband} / {policy.inputSource==='events'?'持久事件':'实时增量'}</dd></dl>:<p>未配置历史记录</p>;}
export function PolicySummary({mode,value}){
 if(!value)return <p>未配置</p>;
 if(mode==='history')return <HistorySummary policy={value.historyPolicy}/>;
 const r=value.rule;
 return <dl className="pc-policy-summary"><dt>条件</dt><dd>{conditionNames[r.kind]}{r.kind==='booleanEquals'?` · 原值 ${r.booleanValue}`:r.kind==='doublePointEquals'?` · ${r.doublePointValue}`:numericKind(r.kind)?` · 阈值 ${r.threshold} / 回差 ${r.hysteresis}`:''}</dd><dt>等级 / 启用</dt><dd>{severityNames[r.severity]||'未分级'} / {value.enabled?'启用':'停用'}</dd><dt>发生 / 恢复延时</dt><dd>{r.activationDelayMillis} / {r.recoveryDelayMillis} 毫秒</dd><dt>处置提示</dt><dd>{r.guidance||'未填'}</dd></dl>;
}
