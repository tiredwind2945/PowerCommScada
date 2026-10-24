const validId=value=>typeof value==='string'&&/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$(?![\s\S])/.test(value);
const validVersion=value=>typeof value==='string'&&/^(0|[1-9][0-9]{0,19})$(?![\s\S])/.test(value)&&BigInt(value)<=18446744073709551615n;
const id=v=>validId(v)&&!/[\r\n]/.test(v);
const version=v=>validVersion(v)&&!/[\r\n]/.test(v);
const keys=(v,list)=>!!v&&typeof v==='object'&&!Array.isArray(v)&&Object.keys(v).length===list.length&&list.every(k=>Object.hasOwn(v,k));
const time=v=>keys(v,['seconds','nanos'])&&typeof v.seconds==='string'&&/^(0|-?[1-9][0-9]{0,18})$(?![\s\S])/.test(v.seconds)&&BigInt(v.seconds)>=-9223372036854775808n&&BigInt(v.seconds)<=9223372036854775807n&&Number.isInteger(v.nanos)&&v.nanos>=0&&v.nanos<1000000000;
export const channelStateNames=Object.freeze({stopped:'已停止（不等同通信故障）',starting:'启动中',connecting:'连接中',initializing:'初始化中',running:'协议运行就绪（点值质量另查）',disconnected:'通信连接已断开',stopping:'停止中',error:'通道运行错误（根因待核查）',unavailable:'Forward未能取得通道状态'});
export function validChannelEvidence(e,rule){

  if(!keys(e,['projectId','nodeId','instanceId','sessionEpoch','configRevision','sequence','sampledTime','channel','requestId'])||!['projectId','nodeId','instanceId','configRevision'].every(k=>id(e[k]))||!['sessionEpoch','sequence'].every(k=>version(e[k])&&e[k]!=='0')||e.requestId==='00000000-0000-0000-0000-000000000000'||typeof e.requestId!=='string'||!/^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$(?![\s\S])/.test(e.requestId)||!time(e.sampledTime))return false;
  const c=e.channel;if(!keys(c,['channelId','generation','state'])||!id(c.channelId)||!Object.hasOwn(channelStateNames,c.state)||!version(c.generation)||(c.state==='unavailable'?c.generation!=='0':c.generation==='0'))return false;
  return !rule||e.projectId===rule.projectId&&e.nodeId===rule.nodeId&&e.configRevision===rule.configRevision&&c.channelId===rule.channelId;
}
