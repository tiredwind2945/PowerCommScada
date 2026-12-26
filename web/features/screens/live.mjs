import {referenceKey, validId, validPoint, validUnsigned} from '../data/model.mjs';
import {validPointCoverage} from '../data/coverage.mjs';
import {invalidateAuthorityViews, isLocalResync} from '../../shared/lifecycle/authority-events.mjs';
import {collectorElements, elementReferences, COLLECTOR_DETAIL_POINTS, COLLECTOR_OVERVIEW_POINTS, ORDINARY_SCREEN_POINTS} from './collector.mjs';

function screenReading(item, document, previous) {
  const {state, availability, coverage} = item;
  if (!['current', 'stale', 'unavailable'].includes(availability)
      || (availability === 'unavailable') !== (state === null))
    throw new Error('画面点值与可用状态不一致。');
  // Screen sequence orders frames. The published screen stream does not carry
  // point-set cursors, so validate the coverage evidence independently.
  if (Object.hasOwn(item, 'coverage') || Object.hasOwn(item, 'configRevision')) {
    if (item.configRevision !== document.revisionId || !validPointCoverage(coverage, availability, state?.point ?? null)
        || (state && (!validPointCoverage(state.coverage, availability, state.point)
          || Object.keys(coverage).some(key => coverage[key] !== state.coverage[key])
          || (coverage.streamTrusted && state.sessionEpoch === '0'))))
      throw new Error('画面点值的覆盖证据或版本无效。');
  }
  if (state !== null) {
    if (!state || state.schemaVersion !== (coverage ? 2 : 1) || (!coverage && Object.hasOwn(state, 'coverage'))
        || state.projectId !== document.scene.projectId || state.nodeId !== item.nodeId
        || state.configRevision !== document.revisionId || !validId(state.instanceId)
        || !validId(state.streamId) || !validUnsigned(state.sessionEpoch)
        || state.availability !== availability || !validPoint(state.point, item.pointId))
      throw new Error('画面点值的版本、来源或质量信息无效。');
    // A cursor change alone must not add a sample to the live mini-trend.
    if (previous && state.instanceId === previous.instanceId && state.streamId === previous.streamId
        && state.sessionEpoch === previous.sessionEpoch && JSON.stringify(state.point) === JSON.stringify(previous.point))
      state.point = previous.point;
  }
  return {state, confirmed: state !== null, ...(coverage ? {coverage, configRevision: item.configRevision} : {})};
}

export function subscribePublishedScreen(document, deviceKey, onUpdate, onError, env = {}) {
  const {scene, revisionId, rowVersion} = document;
  const refs = elementReferences(collectorElements(scene, deviceKey));
  const expected = new Set(refs.map(referenceKey));
  const limit = scene.collector ? COLLECTOR_OVERVIEW_POINTS + (deviceKey ? COLLECTOR_DETAIL_POINTS : 0) : ORDINARY_SCREEN_POINTS;
  const Socket = env.WebSocket || globalThis.WebSocket, timers = env.timers || globalThis;
  let stopped = false, socket = null, timer = null, watchdog = null, retries = 0, readings = {};

  function stop() {
    stopped = true;
    timers.clearTimeout(timer);
    timers.clearTimeout(watchdog);
    socket?.close();
  }
  function disconnect(reason, fatal = false) {
    const old = socket;
    socket = null;
    timers.clearTimeout(watchdog);
    old?.close();
    readings = {};
    onUpdate(readings, false);
    if (fatal || ++retries >= 5) {
      stop();
      onError(fatal ? reason : new Error('画面已连续 5 次同步失败，请刷新。'), true);
    } else {
      timer = timers.setTimeout(connect, 1000 * 2 ** (retries - 1));
      onError(reason, false);
    }
  }
  function connect() {
    if (stopped) return;
    const query = new URLSearchParams({projectId: scene.projectId, screenId: scene.screenId, revisionId, rowVersion});
    if (deviceKey) query.set('deviceKey', deviceKey);
    try {
      const url = new URL(`/api/v1/screens/subscribe?${query}`, env.baseUrl || globalThis.location.href);
      url.protocol = url.protocol === 'https:' ? 'wss:' : 'ws:';
      socket = new Socket(url.href);
    } catch (error) {
      disconnect(error);
      return;
    }
    const connection = socket;
    let sequence = 0n, receivedResync = false;
    const active = () => !stopped && connection === socket;
    function arm() {
      timers.clearTimeout(watchdog);
      watchdog = timers.setTimeout(() => {
        if (active()) disconnect(new Error('画面订阅超时，状态已清除。'));
      }, 8000);
    }
    arm();
    connection.addEventListener('message', event => {
      if (!active() || receivedResync) return;
      try {
        if (typeof event.data !== 'string' || event.data.length > 524288) throw new Error('画面消息超限。');
        const frame = JSON.parse(event.data);
        if (frame.messageType === 'ResyncRequired') {
          // Retire the readings immediately but wait for a possible 1008.
          // The existing watchdog bounds a stalled close.
          receivedResync = true;
          readings = {};
          onUpdate(readings, false);
          connection.close();
          if (!isLocalResync(frame.reason)) invalidateAuthorityViews();
          return;
        }
        if (frame.schemaVersion !== 1 || frame.projectId !== scene.projectId || frame.screenId !== scene.screenId
            || frame.revisionId !== revisionId || frame.rowVersion !== rowVersion || frame.deviceKey !== deviceKey)
          throw Object.assign(new Error('画面范围或版本已变化，请重新读取已发布画面。'), {status: 409});
        const initial = sequence === 0n;
        if (!validUnsigned(frame.sequence) || BigInt(frame.sequence) !== sequence + 1n
            || frame.messageType !== (initial ? 'ScreenSnapshot' : 'ScreenDelta')
            || !Array.isArray(frame.points) || frame.points.length > limit)
          throw new Error('画面消息顺序或点数异常，需要重新同步。');
        const update = {};
        for (const item of frame.points) {
          const key = referenceKey(item);
          if (!expected.has(key) || Object.hasOwn(update, key)) throw new Error('画面点集范围无效。');
          update[key] = screenReading(item, document, readings[key]?.state);
        }
        if (initial && frame.points.length !== expected.size) throw new Error('初始画面快照不完整。');
        arm();
        sequence = BigInt(frame.sequence);
        retries = 0;
        if (initial || frame.points.length) {
          readings = {...readings, ...update};
          onUpdate(readings, true);
        }
      } catch (error) {
        disconnect(error, error.status === 409);
      }
    });
    connection.addEventListener('close', event => {
      if (!active()) return;
      const denied = event?.code === 1008;
      disconnect(denied ? Object.assign(new Error('授权已变化，实时数据已清除。'), {status: 403})
        : new Error('画面连接断开，正在重新同步。'), denied);
      if (denied || (event?.code === 1006 && !receivedResync)) invalidateAuthorityViews();
    });
    connection.addEventListener('error', () => {
      if (!active() || receivedResync) return;
      disconnect(new Error('画面连接异常，正在重新同步。'));
      invalidateAuthorityViews();
    });
  }

  if (refs.length > limit || (deviceKey && !scene.collector?.devices.some(device => device.key === deviceKey))) {
    onError(new Error(`画面范围无效或超过 ${limit} 个不同来源点。`), true);
    return stop;
  }
  onUpdate(readings, false);
  if (refs.length || scene.collector) connect();
  return stop;
}

export function subscribeScene(document, onUpdate, onError, env = {}) {
  return subscribePublishedScreen(document, '', onUpdate, (error, fatal) => {
    if (fatal) onError(error);
  }, env);
}
