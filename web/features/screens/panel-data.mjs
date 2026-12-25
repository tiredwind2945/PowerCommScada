import {createDataClient} from '../data/client.mjs';
import {plotSamples, qualityTone, validPoint, validTime, valueLabel} from '../data/model.mjs';
import {createAlarmClient} from '../alarms/client.mjs';
import {conditionNames, filterCurrentAlarmStates, severityLabel} from '../alarms/model.mjs';
import {formatPointTime, qualityLabel} from './presentation.mjs';
import {panelLimits} from './scene-composition.mjs';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';

const stamp = time => BigInt(time.seconds) * 1000000000n + BigInt(time.nanos);
const time = seconds => ({seconds:String(seconds), nanos:0});
const numeric = new Set(['int64','uint64','decimal','float64']);
const levels = ['critical','major','warning','information','unclassified'];
const problem = message => ({status:'error', message});

// A logical point's history can cover several source nodes. Never connect across
// streams, binding changes, clocks of different trust, or different quality evidence.
function continuous(a, b, gap) {
  const x = a.point, y = b.point;
  const delta = stamp(y.receivedTime) - stamp(x.receivedTime);
  return delta >= 0n && delta <= gap && a.configRevision === b.configRevision &&
    a.instanceId === b.instanceId && a.streamId === b.streamId && a.sessionEpoch === b.sessionEpoch &&
    x.channelId === y.channelId && x.bindingId === y.bindingId && x.sourceGeneration === y.sourceGeneration &&
    x.value.kind === y.value.kind && x.sourceTime?.trust === y.sourceTime?.trust &&
    x.sourceTime?.precision === y.sourceTime?.precision && x.quality.raw?.protocol === y.quality.raw?.protocol &&
    x.quality.raw?.bits === y.quality.raw?.bits;
}

export function projectHistory(result, nodeId) {
  const {from, through, retainedFrom, maximumGapSeconds} = result;
  if (!result.complete || result.truncated) return problem('历史结果不完整');
  if (retainedFrom != null && !validTime(retainedFrom)) return problem('历史保留范围无效');
  const partial = !!retainedFrom && stamp(retainedFrom) > stamp(from);
  const gap = BigInt(maximumGapSeconds) * 1000000000n;
  const samples = [], starts = new Set(), rejected = [];
  let previous = null, missing = 0, nonnumeric = false;
  for (const bucket of result.buckets) {
    let seen = false;
    for (const [i, segment] of bucket.segments.entries()) {
      if (i > 0) previous = null; // The server explicitly split the segment.
      for (const sample of segment.representatives) {
        if (sample.sourceKind === 'calculated' || sample.nodeId !== nodeId) {
          previous = null;
          continue;
        }
        seen = true;
        const {point} = sample;
        if (!segment.numeric || !numeric.has(point.value?.kind) || qualityTone(point.quality) !== 'good') {
          previous = null;
          nonnumeric ||= !numeric.has(point.value?.kind);
          rejected.push({time:point.receivedTime, value:valueLabel(point.value), quality:qualityLabel(point.quality)});
          continue;
        }
        if (!previous || !continuous(previous, sample, gap)) starts.add(samples.length);
        samples.push(sample);
        previous = sample;
      }
    }
    if (!seen) {missing++; previous = null;}
  }
  const chart = plotSamples(samples, {from, through});
  if (!chart) return {status:'empty', partial, from, through, rejected, message:nonnumeric ? '所选来源没有数值样本'
    : rejected.length ? '所选来源没有有效品质样本' : '所选来源在此时段无历史记录'};
  const paths = [];
  for (const [i,p] of chart.points.entries()) {
    if (starts.has(i)) paths.push([]);
    const {point} = samples[i];
    paths.at(-1).push({...p, label:p.label + ' · 源时间 ' + formatPointTime(point.sourceTime)});
  }
  const last = samples.at(-1).point;
  return {status:'ready', from, through, partial, missing, paths, rejected,
    minimum:chart.minimum, maximum:chart.maximum, lastValue:valueLabel(last.value), lastTime:last.receivedTime};
}

export function projectAlarms(result, panel, revisionId) {
  if (result.configRevision !== revisionId) return problem('告警版本已变化，等待画面同步');
  if (result.complete === false || result.truncated || new Set(result.states.map(r => r.rule.ruleId)).size !== result.states.length)
    return problem('告警状态快照不完整');
  const matching = filterCurrentAlarmStates(result.states, {
    severity:panel.severity, confirmation:panel.unconfirmed ? 'false' : 'all'
  });
  const uncertain = matching.filter(({state}) => !state.synchronized || state.indeterminate).length;
  const active = matching.filter(({state}) => state.active);
  const rank = rule => levels.indexOf(rule.severity || 'unclassified');
  active.sort((a,b) => rank(a.rule) - rank(b.rule) || Number(a.state.acknowledged) - Number(b.state.acknowledged)
    || a.rule.ruleId.localeCompare(b.rule.ruleId));
  const rows = active.slice(0, panel.rows).map(({state,rule,inhibitionStatus}) => {
    const flags = [];
    if (!state.synchronized || state.indeterminate) flags.push('待核实');
    if (state.shelvingActive) flags.push('搁置');
    if (inhibitionStatus === 'suppressed') flags.push('抑制');
    if (inhibitionStatus === 'unknown') flags.push('抑制待核实');
    const point = state.lastPoint;
    const evidence = validPoint(point,rule.pointId)
      ? [valueLabel(point.value),qualityLabel(point.quality),'接收 ' + formatPointTime(point.receivedTime),
        '源时间 ' + formatPointTime(point.sourceTime)].join(' · ') : '';
    return {ruleId:rule.ruleId, pointId:rule.pointId, severity:rule.severity, level:severityLabel(rule),
      acknowledged:state.acknowledged, condition:conditionNames[rule.kind], flags, evidence,
      node:rule.nodeId || '计算点', occurrenceId:state.occurrenceId};
  });
  return {status:rows.length ? 'ready' : 'empty', total:active.length, uncertain, rows,
    message:uncertain ? '告警状态待核实' : '暂无匹配的活动告警'};
}

export function panelKey({projectId}, {panel, binding}) {
  return JSON.stringify(panel.type === 'alarms'
    ? [projectId,'alarms',panel.severity,panel.unconfirmed,panel.rows]
    : [projectId,'history',binding?.pointId,binding?.nodeId,panel.minutes]);
}

// One states call for all filters. A single full aggregate serves every requested
// source of a logical point within the same time window. Keep only the projections.
function requests(documents) {
  const alarms = new Map(), histories = new Map();
  for (const {scene} of documents) for (const e of scene.elements) {
    if (e.panel?.type === 'alarms') alarms.set(panelKey(scene,e),e.panel);
    if (e.panel?.type !== 'history' || !e.binding) continue;
    const {pointId,nodeId} = e.binding, {minutes} = e.panel;
    const id = JSON.stringify([pointId,minutes]);
    if (!histories.has(id)) histories.set(id,{pointId,minutes,views:new Map()});
    histories.get(id).views.set(panelKey(scene,e),nodeId);
  }
  return {alarms,histories:[...histories.values()]};
}

function failure(error) {
  if (error.status === 403) return problem('无权读取此数据');
  if (error.status === 409) return problem('数据版本已变化');
  if ([413,422].includes(error.status)) return problem('历史记录过多，请缩短时段');
  if (error.status === 502) return problem('返回数据未通过校验');
  return problem('读取失败，等待重试');
}

export function watchPanelData(documents, onChange, onExpired, {fetcher, timers = globalThis, now = Date.now} = {}) {
  if (!documents?.length) return () => {};
  const {scene:{projectId}, revisionId} = documents[0];
  const {alarms, histories} = requests(documents);
  if (!alarms.size && !histories.length) return () => {};
  const entries = new Map();
  const updateAll = state => {
    for (const {views} of [...histories,{views:alarms}]) for (const key of views.keys()) entries.set(key,state);
    onChange(new Map(entries));
  };
  if (!revisionId || documents.some(d => d.scene.projectId !== projectId || d.revisionId !== revisionId) ||
      histories.length > panelLimits.history || alarms.size > panelLimits.alarms) {
    updateAll(problem('画面范围或版本不匹配'));
    return () => {};
  }
  const history = createDataClient({projectId,purpose:'history'},fetcher);
  const alarm = createAlarmClient({projectId},fetcher);
  const controllers = new Set(), scheduled = new Set();
  let stopped = false;
  const unsubscribe = subscribeAuthorityInvalidation(() => {
    if (stopped) return;
    stop();
    updateAll(problem('授权已变化，请重新读取画面'));
  });
  function stop() {
    stopped = true;
    unsubscribe();
    for (const timer of scheduled) timers.clearTimeout(timer);
    for (const controller of controllers) controller.abort();
  }
  function schedule(callback, delay) {
    if (stopped) return;
    const timer = timers.setTimeout(() => {scheduled.delete(timer);if (!stopped) void callback();},delay);
    scheduled.add(timer);
  }
  async function read(views, load, project, timeout) {
    const controller = new AbortController();
    controllers.add(controller);
    const timer = timers.setTimeout(() => controller.abort(),timeout);
    try {
      const response = await load(controller.signal);
      if (stopped) return;
      controller.signal.throwIfAborted();
      for (const [key,view] of views) entries.set(key,project(response,view));
    } catch (error) {
      if (stopped) return;
      if (error.status === 401) {
        stop();updateAll(problem('登录已过期'));onExpired?.();return;
      }
      for (const key of views.keys()) entries.set(key,failure(error));
    } finally {
      controllers.delete(controller);timers.clearTimeout(timer);
    }
    onChange(new Map(entries));
  }
  async function refreshAlarms() {
    await read(alarms, signal => alarm.states(signal), (body, panel) => projectAlarms(body,panel,revisionId), 10000);
    schedule(refreshAlarms, 5000);
  }
  async function refreshHistory() {
    const end = Math.floor(now()/1000);
    const jobs = histories.slice();
    async function worker() {
      while (!stopped && jobs.length) {
        const {views,pointId,minutes} = jobs.shift();
        const range = {from:time(end-minutes*60),through:time(end)};
        // 60 equal buckets. A missing bucket always breaks the drawn curve.
        await read(views, signal => history.aggregate(pointId,range,minutes,minutes*2,signal),projectHistory,23000);
      }
    }
    await Promise.all([worker(), worker()]);
    schedule(refreshHistory,30000);
  }
  if (alarms.size) void refreshAlarms();
  if (histories.length) void refreshHistory();
  return stop;
}
