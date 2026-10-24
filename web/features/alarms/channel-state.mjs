import {validChannelEvidence,channelStateNames} from './channel-evidence.mjs';
export {channelStateNames} from './channel-evidence.mjs';
const keys=(v,list)=>!!v&&typeof v==='object'&&!Array.isArray(v)&&Object.keys(v).length===list.length&&list.every(k=>Object.hasOwn(v,k));
const time=v=>keys(v,['seconds','nanos'])&&typeof v.seconds==='string'&&/^(0|-?[1-9][0-9]{0,18})$(?![\s\S])/.test(v.seconds)&&BigInt(v.seconds)>=-9223372036854775808n&&BigInt(v.seconds)<=9223372036854775807n&&Number.isInteger(v.nanos)&&v.nanos>=0&&v.nanos<1000000000;
const reasons=Object.freeze({expired:'观测已过期',session_unavailable:'节点会话不可用',configuration_changed:'配置切换或状态核查'});
export function validChannelState(value,rule){
  if(!keys(value,['schemaVersion','status','reason','evidence','receivedTime','validForMillis'])||value.schemaVersion!==1||!Number.isInteger(value.validForMillis)||value.validForMillis<0||value.validForMillis>6000)return false;
  if(value.status==='unknown')return value.reason==='not_observed'&&value.evidence===null&&value.receivedTime===null&&value.validForMillis===0;
  if(value.status==='current'?value.reason!==''||value.validForMillis<1:value.status!=='stale'||!Object.hasOwn(reasons,value.reason)||value.validForMillis!==0)return false;
  return time(value.receivedTime)&&validChannelEvidence(value.evidence,rule);
}
const arrival=new WeakMap();
export function markChannelStateReceived(value,requestStarted){if(value&&Number.isFinite(requestStarted))arrival.set(value,requestStarted);}
export function remainingChannelValidity(value,now=performance.now()){
  const started=arrival.get(value),elapsed=now-started;
  return value?.status==='current'&&Number.isFinite(started)&&Number.isFinite(elapsed)&&elapsed>=0?Math.max(0,value.validForMillis-elapsed):0;
}
export function channelStateLabel(value,remaining=remainingChannelValidity(value)){
  if(!validChannelState(value)||value.status==='unknown')return '采集通道：状态未知（尚无可信观测）';
  if(value.status==='stale'||remaining<=0)return `采集通道：状态未知（${reasons[value.reason]||reasons.expired}）`;
  return `采集通道：${channelStateNames[value.evidence.channel.state]}`;
}
