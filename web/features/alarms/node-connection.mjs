import {validVersion} from './model.mjs';
const reasons=Object.freeze({
 transport_disconnected:'传输连接中断，根因待核查',
 protocol_rejected:'会话校验拒绝',
 session_timeout:'会话期限到达',
 center_revoked:'中心撤销，原因待核查',
 configuration_changed:'发布配置刷新',
 session_replaced:'新认证会话替换',
 service_stopped:'中心服务停止',
 center_processing_failed:'中心处理失败或容量受限',
});
export function validNodeConnection(value){
 if(!value||typeof value!=='object'||Array.isArray(value)||!['observedTime,schemaVersion,sessionEpoch,status','disconnectReason,observedTime,schemaVersion,sessionEpoch,status'].includes(Object.keys(value).sort().join(','))||value.schemaVersion!==1||!['unknown','connected','disconnected'].includes(value.status)||!validVersion(value.sessionEpoch))return false;
 if(Object.hasOwn(value,'disconnectReason')&&(value.status!=='disconnected'||typeof value.disconnectReason!=='string'||!Object.hasOwn(reasons,value.disconnectReason)))return false;
 if(value.status==='unknown')return value.sessionEpoch==='0'&&value.observedTime===null;
 const time=value.observedTime;
 return value.sessionEpoch!=='0'&&!!time&&Object.keys(time).sort().join(',')==='nanos,seconds'&&typeof time.seconds==='string'&&/^(0|-?[1-9][0-9]{0,18})$/.test(time.seconds)&&BigInt(time.seconds)>=-9223372036854775808n&&BigInt(time.seconds)<=9223372036854775807n&&Number.isInteger(time.nanos)&&time.nanos>=0&&time.nanos<1000000000;
}
export function nodeConnectionLabel(value){
 if(!validNodeConnection(value)||value.status==='unknown')return '节点会话：未知（当前进程暂无连接观测）';
 if(value.status==='disconnected'&&value.disconnectReason)return `节点会话：${reasons[value.disconnectReason]}（不等同现场通道故障）`;
 return value.status==='connected'?'节点会话：已连接（数据同步另行核对）':'节点会话：已观察到断开（不等同现场通道故障）';
}
