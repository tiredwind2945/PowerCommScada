import {outputDisplayState} from '../forwarding/runtime-model.mjs';

const labels={running:'运行中',connecting:'连接中',initializing:'初始化',starting:'启动中',disconnected:'已断开',error:'异常',stopped:'已停止',stopping:'停止中',unavailable:'不可观测',outputBlocked:'输出受阻'};
const time=value=>value ? new Date(value).toLocaleString('zh-CN',{timeZone:'Asia/Shanghai',hour12:false}) : '暂无';
const count=value=>{try{return BigInt(value).toLocaleString('en-US');}catch{return '未知';}};
// Only a current, definite channel state is suitable for the online filter.
export function channelConnectivity(state,disabled=false) {
  if(disabled)return 'unknown';
  if(state==='running')return 'online';
  if(['disconnected','stopped','error'].includes(state))return 'offline';
  return 'unknown';
}
export function channelTreeObservation({nodeId,channelId,destination, runtime, inputs, now,localState}) {
  if(localState!==undefined){
    const input=inputs?.channels?.find(item=>item.id===channelId&&item.nodeId===nodeId),disabled=input?.enabled===false;
    const isDisabled=destination?destination.enabled===false:disabled;
    const label=isDisabled?'已停用':labels[localState]||'待核验',tone=isDisabled?'neutral':localState==='running'?'good':['error','disconnected','stopped'].includes(localState)?'bad':localState==='unavailable'?'unknown':labels[localState]?'pending':'unknown';
    const settings=destination?destination[destination.protocol]:input?.settings;
    const address=settings?.listenAddress?`监听 ${settings.listenAddress}:${settings.port}`:settings?.remoteAddress?`${destination?'发送至':'采集地址'} ${settings.remoteAddress}:${settings.remotePort??settings.port}`:'地址待核验';
    const details=[address];
    if(settings?.commonAddress!==undefined)details.push(`公共地址 ${settings.commonAddress}`);
    if(destination)details.push('运行状态不代表上级已连接或收到数据');
    return {label,tone,connectivity:channelConnectivity(localState,isDisabled),details,summary:{address,commonAddress:settings?.commonAddress,protocolLabel:({iec104Server:'IEC 104',udpSender:'UDP',modbusTcpServer:'Modbus TCP'})[destination?.protocol]||'IEC 104',recentLabel:destination?'最近发送':'最近接收',recentValue:'待核验',quantityLabel:destination?'累计发送':'累计接收',quantityValue:'待核验',failureLabel:'',failureValue:'待核验'}};
  }
  const node=runtime?.result?.nodes?.find(item=>item.nodeId===nodeId);
  const observation=node?.observation;
  const elapsed=Math.max(0,now-(runtime?.started??now));
  const fresh=!!observation && observation.status==='current' && elapsed<observation.validForMillis;
  const output=destination&&node?.outputs.find(item=>item.destinationId===destination.destinationId);
  const row=observation?.runtimeStatistics.find(item=>item.channelId===(destination?output?.channelId:channelId));
  const input=inputs?.channels?.find(item=>item.id===channelId&&item.nodeId===nodeId);
  const settings=destination?destination[destination.protocol]:input?.settings;
  const disabled=destination ? destination.enabled===false : input?.enabled===false;
  const state=destination?outputDisplayState(row):row?.state;
  const label=disabled?'已停用':!fresh||!row?'待核验':labels[state]||'状态未知';
  const tone=disabled?'neutral':!fresh||!row||state==='unavailable'||!labels[state]?'unknown':['disconnected','error','outputBlocked','stopped'].includes(state)?'bad':state==='running'?'good':'pending';
  const address=settings?.listenAddress ? `监听 ${settings.listenAddress}:${settings.port}` : settings?.remoteAddress ? `${destination?'发送至 ':'采集地址 '}${settings.remoteAddress}:${settings.remotePort??settings.port}` : inputs?.error||'地址待核验';
  const details=[address];
  if(settings?.commonAddress!==undefined)details.push(`公共地址 ${settings.commonAddress}`);
  if(row){
    if(!fresh)details.push('以下为上次观测，当前状态待核验');
    if(destination){
      const udp=!!row.udp;
      details.push(`${udp?'最近发送':'最近提交'} ${time(udp?row.udp.lastSendTime:row.lastSubmitTime)}`);
      details.push(`${udp?'本机已发送':'已提交请求'} ${count(udp?row.udp.sentDatagrams:row.submittedRequests)} ${udp?'个数据报':'次'}`);
      details.push(`累计${udp?'拒绝':'失败'} ${count(udp?row.udp.rejectedRequests:row.failedRequests)} 次`);
    } else {
      details.push(`最近接收 ${time(row.lastReceiveTime)}`);
      details.push(`累计接收 ${count(row.receivedPoints)} 点值`);
    }
  } else details.push('暂无通道运行观测');
  if(destination)details.push('运行状态不代表上级已收到数据');
  const udp=destination?.protocol==='udpSender';
  const recentLabel=destination?(udp?'最近发送':'最近提交'):'最近接收';
  const recentTime=destination?(udp?row?.udp?.lastSendTime:row?.lastSubmitTime):row?.lastReceiveTime;
  const recentValue=!fresh||!row?'待核验':recentTime?time(recentTime):'暂无记录';
  const quantityLabel=destination?(udp?'本机已发送':'已提交请求'):'累计接收';
  const quantity=destination?(udp?row?.udp?.sentDatagrams:row?.submittedRequests):row?.receivedPoints;
  const quantityValue=!fresh||!row?'待核验':`${count(quantity)} ${destination?(udp?'个数据报':'次'):'点值'}`;
  const failureLabel=destination?(udp?'拒绝':'失败'):'';
  const failureValue=!destination?'—':!fresh||!row?'待核验':`${count(udp?row.udp?.rejectedRequests:row.failedRequests)} 次`;
  const protocol=destination?.protocol||input?.protocol;
  const protocolLabel={iec104:'IEC 104',iec104Server:'IEC 104',udpSender:'UDP',iec61850:'IEC 61850','modbus-tcp':'Modbus TCP'}[protocol]||protocol||'协议待核验';
  return {label,tone,connectivity:fresh&&row?channelConnectivity(state,disabled):'unknown',details,summary:{address,commonAddress:settings?.commonAddress,protocolLabel,recentLabel,recentValue,quantityLabel,quantityValue,failureLabel,failureValue}};
}
