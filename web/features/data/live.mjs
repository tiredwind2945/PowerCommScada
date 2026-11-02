import {invalidateAuthorityViews} from '../../shared/lifecycle/authority-events.mjs';
import {createDataClient, validatePointSet} from './client.mjs';
import {referenceKey, pageReferences, validCalculatedHistory, historyProjection} from './model.mjs';
// A visible page owns one authenticated socket, with a hard 32-reference bound.
export function subscribePage({projectId, activeRevisionId, points}, onUpdate, onError, environment = {}) {
  const references = pageReferences(points);
  const calculated=points.filter(point=>point.sourceStatus==='calculated'&&point.canReadRealtime);
  const calculatedReadings={},calculatedSockets=[];
  const Socket = environment.WebSocket || globalThis.WebSocket;
  const timers = environment.timers || globalThis;
  const client = createDataClient({projectId}, environment.fetch || globalThis.fetch);
  let stopped = false, socket = null, timer = null, retries = 0;
  const abort = new AbortController();
  let readings = Object.fromEntries(references.map(ref => [referenceKey(ref), {state: null, confirmed: false}]));
  const emit = () => {if (!stopped) onUpdate({...readings,...calculatedReadings});};
  function clear() {for(const point of calculated)calculatedReadings[referenceKey({pointId:point.pointId})]={state:null,confirmed:false};readings = Object.fromEntries(references.map(ref => [referenceKey(ref), {state: null, confirmed: false}]));emit();}
  function apply(body, confirmed) {
    readings = Object.fromEntries(body.points.map(item => [referenceKey(item), {state: item.state, confirmed}]));
    emit();
  }
  function stop() {stopped = true;abort.abort();if (timer !== null) timers.clearTimeout(timer);socket?.close();socket = null;for(const connection of calculatedSockets)connection.close();}
  function fail(reason, fatal = false) {
    clear();
    if (!fatal && ++retries >= 5) {
      onError(new Error(`${reason.message} 已连续 5 次同步失败，请点击“重新同步”。`));stop();return;
    }
    onError(reason);
    if (fatal) stop();
    else if (!stopped && timer === null) timer = timers.setTimeout(() => {timer = null;void sync();}, Math.min(30000, 1000 * 2 ** Math.max(retries - 1, 0)));
  }
  async function sync() {
    if (stopped) return;
    try {
      const initial = await client.pointSet(references, activeRevisionId, points, abort.signal);
      if (stopped) return;
      apply(initial, false);
      const query = new URLSearchParams({projectId, points: JSON.stringify(references)});
      const url = new URL(`/api/v1/realtime/points/set/subscribe?${query}`, environment.baseUrl || globalThis.location.href);
      url.protocol = url.protocol === 'https:' ? 'wss:' : 'ws:';
      const connection = new Socket(url.href);socket = connection;
      connection.addEventListener('message', event => {
        if (stopped || socket !== connection) return;
        try {
          if (typeof event.data !== 'string' || event.data.length > 525312) throw new Error('实时响应超过页面预算，请缩小页大小。');
          const message = JSON.parse(event.data);
          if (message.schemaVersion !== 1) throw new Error('未知实时消息版本。');
          if (message.messageType === 'PointStates') {apply(validatePointSet(message.states, projectId, references, activeRevisionId, points), true);retries = 0;}
          else if (message.messageType === 'ResyncRequired') {clear();invalidateAuthorityViews();connection.close();}
          else throw new Error('实时消息格式无效。');
        } catch (reason) {fail(reason, true);}
      });
      connection.addEventListener('close', event => {
        if (stopped || socket !== connection) return;
        socket = null;
        const denied = event.code === 1008;
        if (denied || event.code === 1006) invalidateAuthorityViews();
        fail(Object.assign(new Error(denied ? '当前授权已变化，已清除实时数据。' : '实时连接断开，正在重新同步。'), denied ? {status: 403} : {}), denied);
      });
      connection.addEventListener('error', () => connection.close());
    } catch (reason) {
      if (!stopped) fail(reason, [401, 403, 409, 413, 502].includes(reason.status) || reason.code === 'REALTIME_RESPONSE_LIMIT');
    }
  }
  if (references.length+calculated.length > 32 || new Set(references.map(referenceKey)).size !== references.length) {onError(new Error('实时页面最多订阅 32 个不同点位。'));return stop;}
  for(const point of calculated){
    const id=referenceKey({pointId:point.pointId});calculatedReadings[id]={state:null,confirmed:false};
    const query=new URLSearchParams({projectId,pointId:point.pointId});
    const url=new URL(`/api/v1/calculations/subscribe?${query}`,environment.baseUrl||globalThis.location.href);url.protocol=url.protocol==='https:'?'wss:':'ws:';
    const connection=new Socket(url.href);calculatedSockets.push(connection);
    connection.addEventListener('message',event=>{
      if(stopped)return;try{
        if(typeof event.data!=='string'||event.data.length>65536)throw new Error('计算响应超过页面预算。');
        const envelope=JSON.parse(event.data),value=envelope.point;
        if(envelope.schemaVersion!==1||envelope.messageType!=='CalculatedPoint'||!validCalculatedHistory(value,point.pointId)||value.projectId!==projectId||value.configRevision!==activeRevisionId)throw new Error('计算来源、修订或证据无法核验。');
        calculatedReadings[id]={confirmed:true,state:{sourceKind:'calculated',projectId,configRevision:value.configRevision,availability:value.availability,point:historyProjection(value),calculation:value}};emit();
      }catch(reason){fail(reason,true);}
    });
    connection.addEventListener('close',()=>{if(!stopped)fail(Object.assign(new Error('计算订阅已关闭，请重新核验当前权限。'),{status:403}),true);});
    connection.addEventListener('error',()=>connection.close());
  }
  emit();if (references.length) void sync();
  return stop;
}
