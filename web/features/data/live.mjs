import {invalidateAuthorityViews, isLocalResync} from '../../shared/lifecycle/authority-events.mjs';
import {createDataClient, validatePointSet} from './client.mjs';
import {referenceKey, pageReferences, validCalculatedSummary, historyProjection} from './model.mjs';
export function subscribePage({projectId, activeRevisionId, points, webSocketFirst = false}, onUpdate, onError, environment = {}) {
  const references = pageReferences(points);
  const calculated = points.filter(point => point.sourceStatus === 'calculated' && point.canReadRealtime);
  if (points.length > 100 || new Set(references.map(referenceKey)).size !== references.length || new Set(calculated.map(point=>point.pointId)).size !== calculated.length) {
    onError(new Error('实时页面最多订阅 100 个不同点位。'));
    return () => {};
  }
  // Keep each point-set request within the existing server's 32-point contract.
  const ordinary = points.filter(point=>pageReferences([point]).length), starters = [];
  for (let i = 0; i < ordinary.length; i += 32) {
    const chunk=ordinary.slice(i,i+32);
    starters.push((update,error)=>subscribePointSet({projectId,activeRevisionId,references:pageReferences(chunk),points:chunk,webSocketFirst},update,error,environment));
  }
  if(calculated.length)starters.push((update,error)=>subscribeCalculatedSet({projectId,activeRevisionId,points:calculated},update,error,environment));
  const readings = Array.from({length: starters.length}, () => ({})), stops = [];
  let stopped = false;
  const stop = () => {if (stopped) return;stopped = true;for (const cancel of stops) cancel();};
  starters.forEach((start, index) => {
    if (stopped) return;
    const cancel = start(next => {
      if (stopped) return;
      readings[index] = next;
      onUpdate(Object.assign({}, ...readings));
    }, reason => {
      if (stopped) return;
      if ([401, 403, 409].includes(reason.status)) {
        onUpdate({});stop();
      }
      onError(reason);
    });
    if (stopped) cancel(); else stops.push(cancel);
  });
  return stop;
}

// One acquisition group uses the original 32-point point-set contract.
export function subscribePointSet({projectId, activeRevisionId, references, points, webSocketFirst, requireActiveRevision=false}, onUpdate, onError, environment = {}) {
  const Socket = environment.WebSocket || globalThis.WebSocket;
  const timers = environment.timers || globalThis;
  const client = createDataClient({projectId}, environment.fetch || globalThis.fetch);
  let stopped = false, socket = null, timer = null, firstFrameDeadline = null, retries = 0;
  const abort = new AbortController();
  let readings = Object.fromEntries(references.map(ref => [referenceKey(ref), {state: null, confirmed: false}]));
  const emit = () => {if (!stopped) onUpdate({...readings});};
  function clear() {readings = Object.fromEntries(references.map(ref => [referenceKey(ref), {state: null, confirmed: false}]));emit();}
  function apply(body, confirmed) {
    readings = Object.fromEntries(body.points.map(item => [referenceKey(item), {state: item.state, confirmed,
      ...(item.coverage?{coverage:item.coverage,configRevision:item.configRevision}:{})}]));
    emit();
  }
  function cancelFirstFrameDeadline() {
    if (firstFrameDeadline === null) return;
    timers.clearTimeout(firstFrameDeadline);firstFrameDeadline = null;
  }
  function stop() {stopped = true;abort.abort();cancelFirstFrameDeadline();if (timer !== null) timers.clearTimeout(timer);socket?.close();socket = null;}
  function fail(reason, fatal = false) {
    clear();
    if (!fatal && ++retries >= 5) {
      stop();onError(new Error(`${reason.message} 已连续 5 次同步失败，请点击“刷新”。`),true);return;
    }
    if (fatal) stop();
    else if (!stopped && timer === null) timer = timers.setTimeout(() => {timer = null;void sync();}, Math.min(30000, 1000 * 2 ** Math.max(retries - 1, 0)));
    onError(reason,fatal);
  }
  function checkRevision(body) {
    if(requireActiveRevision && body.points.some(item=>
      item.state && item.state.configRevision!==activeRevisionId || item.coverage && item.configRevision!==activeRevisionId))
      throw Object.assign(new Error('点位运行版本已变化，请重新读取已发布画面。'),{status:409});
    return body;
  }
  const fatalHttpError = reason => [401, 403, 409, 413, 502].includes(reason.status) || reason.code === 'REALTIME_RESPONSE_LIMIT';
  async function diagnoseFirstFrame(disconnected) {
    try {
      checkRevision(await client.pointSet(references, activeRevisionId, points, abort.signal));
    } catch (reason) {
      if (!stopped) fail(reason, fatalHttpError(reason));
      return;
    }
    if (!stopped) fail(disconnected);
  }
  async function sync() {
    if (stopped) return;
    try {
      if (!webSocketFirst) {
        const initial = checkRevision(await client.pointSet(references, activeRevisionId, points, abort.signal));
        if (stopped) return;
        apply(initial, false);
      }
      const query = new URLSearchParams({projectId, points: JSON.stringify(references)});
      const url = new URL(`/api/v1/realtime/points/set/subscribe?${query}`, environment.baseUrl || globalThis.location.href);
      url.protocol = url.protocol === 'https:' ? 'wss:' : 'ws:';
      const connection = new Socket(url.href);socket = connection;
      let receivedFirstFrame = false, accepting = true, receivedResync = false;
      const disconnect=()=>{
        if(stopped||socket!==connection||!accepting)return;
        accepting=false;clear();connection.close();
      };
      if (webSocketFirst) firstFrameDeadline = timers.setTimeout(disconnect, 6500);
      connection.addEventListener('message', event => {
        if (stopped || socket !== connection || !accepting) return;
        try {
          if (typeof event.data !== 'string' || event.data.length > 525312) throw new Error('实时响应超过页面预算，请缩小页大小。');
          const message = JSON.parse(event.data);
          if (message.schemaVersion !== 1) throw new Error('未知实时消息版本。');
          if (message.messageType === 'PointStates') {
            const snapshot = checkRevision(validatePointSet(message.states, projectId, references, activeRevisionId, points));
            receivedFirstFrame = true;cancelFirstFrameDeadline();retries = 0;apply(snapshot, true);
          }
          else if (message.messageType === 'ResyncRequired') {
            receivedResync = true;
            disconnect();
            if (!isLocalResync(message.reason)) invalidateAuthorityViews();
          }
          else throw new Error('实时消息格式无效。');
        } catch (reason) {fail(reason, true);}
      });
      connection.addEventListener('close', event => {
        if (stopped || socket !== connection) return;
        socket = null;cancelFirstFrameDeadline();
        const denied = event.code === 1008;
        const reason = Object.assign(new Error(denied ? '当前授权已变化，已清除实时数据。' : '实时连接断开，正在重新连接。'), denied ? {status: 403} : {});
        if (webSocketFirst && !receivedFirstFrame && !denied) {
          void diagnoseFirstFrame(reason);
          return;
        }
        fail(reason, denied);
        if (denied || (event.code === 1006 && !receivedResync)) invalidateAuthorityViews();
      });
      connection.addEventListener('error', disconnect);
    } catch (reason) {
      if (!stopped) {
        if (webSocketFirst) void diagnoseFirstFrame(reason);
        else fail(reason, fatalHttpError(reason));
      }
    }
  }
  emit();if (references.length) void sync();
  return stop;
}

function subscribeCalculatedSet({projectId, activeRevisionId, points}, onUpdate, onError, environment = {}) {
  const Socket=environment.WebSocket||globalThis.WebSocket, timers=environment.timers||globalThis;
  const ids=points.map(point=>point.pointId), expected=new Set(ids);
  let stopped=false,socket=null,timer=null,retries=0;
  function clear(){if(!stopped)onUpdate(Object.fromEntries(ids.map(pointId=>[referenceKey({pointId}),{state:null,confirmed:false}])));}
  function stop(){stopped=true;if(timer!==null)timers.clearTimeout(timer);timer=null;const old=socket;socket=null;old?.close();}
  function fail(reason,fatal=false){
    clear();
    if(!fatal&&++retries>=5){onError(new Error(`${reason.message} 已连续 5 次同步失败，请点击“刷新”。`));stop();return;}
    onError(reason);if(fatal)stop();else if(!stopped&&timer===null)timer=timers.setTimeout(()=>{timer=null;connect();},Math.min(30000,1000*2**Math.max(retries-1,0)));
  }
  function connect(){
    if(stopped)return;
    const query=new URLSearchParams({projectId,pointIds:JSON.stringify(ids)});
    const url=new URL(`/api/v1/calculations/points/subscribe?${query}`,environment.baseUrl||globalThis.location.href);
    url.protocol=url.protocol==='https:'?'wss:':'ws:';
    let connection;
    try{connection=new Socket(url.href);socket=connection;}catch(reason){fail(reason);return;}
    let accepting=true, receivedResync=false;
    const disconnect=()=>{
      if(stopped||socket!==connection||!accepting)return;
      accepting=false;clear();connection.close();
    };
    connection.addEventListener('message',event=>{
      if(stopped||socket!==connection||!accepting)return;
      try{
        if(typeof event.data!=='string'||event.data.length>525312)throw new Error('计算点集响应超过页面预算。');
        const envelope=JSON.parse(event.data);
        if(envelope.schemaVersion!==1)throw new Error('未知计算点集消息版本。');
        if(envelope.messageType==='ResyncRequired'){
          receivedResync=true;
          disconnect();
          if(!isLocalResync(envelope.reason))invalidateAuthorityViews();
          return;
        }
        const body=envelope.states;
        if(envelope.messageType!=='CalculatedPoints'||body?.schemaVersion!==1||body.projectId!==projectId||!Array.isArray(body.points)||body.points.length!==ids.length)throw new Error('计算点集范围无法核验。');
        const remaining=new Set(expected),next={};
        for(const entry of body.points){
          if(!entry||Object.keys(entry).length!==2||!remaining.delete(entry.pointId)||!Object.hasOwn(entry,'point'))throw new Error('计算点集内容无法核验。');
          const value=entry.point;
          if(value!==null&&(!validCalculatedSummary(value,entry.pointId)||value.projectId!==projectId||value.configRevision!==activeRevisionId))throw new Error('计算来源或修订无法核验。');
          next[referenceKey({pointId:entry.pointId})]={confirmed:true,state:value?{sourceKind:'calculated',projectId,configRevision:value.configRevision,availability:value.availability,point:historyProjection(value),calculation:value}:null};
        }
        retries=0;onUpdate(next);
      }catch(reason){fail(reason,true);}
    });
    connection.addEventListener('close',event=>{
      if(stopped||socket!==connection)return;socket=null;const denied=event.code===1008;
      if(denied||(event.code===1006&&!receivedResync))invalidateAuthorityViews();
      fail(Object.assign(new Error(denied?'计算点授权已变化，已清除实时数据。':'计算点连接断开，正在重新连接。'),denied?{status:403}:{}),denied);
    });
    connection.addEventListener('error',disconnect);
  }
  clear();connect();return stop;
}
