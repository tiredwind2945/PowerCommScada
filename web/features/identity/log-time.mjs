import {fromUtc,toUtc} from './model.mjs';

export const logTimePresets=Object.freeze([['1','最近 1 小时'],['24','最近 24 小时'],['168','最近 7 天'],['all','不限时间']]);

// Relative presets are evaluated for a new query, never on the next page.
export function logTimeFields(selection, now=Date.now()) {
  if(selection.preset==='all')return {from:'',until:''};
  if(selection.preset==='custom')return {from:selection.from||'',until:selection.until||''};
  const hours=Number(selection.preset);
  return {from:fromUtc(new Date(now-hours*3600000).toISOString()),until:fromUtc(new Date(now).toISOString())};
}

export function logTimeBounds(selection, now=Date.now()) {
  if(selection.preset!=='custom')return {from:selection.preset==='all'?null:now-Number(selection.preset)*3600000,
    until:selection.preset==='all'?null:now};
  const {from,until}=logTimeFields(selection);
  const start=from?Date.parse(toUtc(from)):null,end=until?Date.parse(toUtc(until)):null;
  if(start!==null&&end!==null&&start>=end)throw new Error('开始时间须早于结束时间。');
  return {from:start,until:end};
}
