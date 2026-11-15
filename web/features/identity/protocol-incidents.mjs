import {defaultAuditFilters,auditQuery} from './model.mjs';
const protocolModule='integration.forward.protocol';
export function protocolIncidentQuery(row,scope='project'){
  if(row?.moduleId!==protocolModule||!row.context?.sourceId||!row.subjectId||!row.context?.configRevision)return null;
  return auditQuery({...defaultAuditFilters(),auditScope:scope,sourceId:row.context.sourceId,subjectId:row.subjectId,moduleId:protocolModule,configRevision:row.context.configRevision,from:'',until:''});
}
export function protocolIncidentRows(rows,sourceId){
  return rows.filter(r=>r.moduleId===protocolModule&&r.context?.sourceId===sourceId&&/^[1-9][0-9]{0,19}$/.test(r.details?.sourceEventSequence||''))
    .slice().sort((a,b)=>{const x=BigInt(a.details.sourceEventSequence),y=BigInt(b.details.sourceEventSequence);return x<y?-1:x>y?1:0;});
}
export function protocolPhaseLabel(phase){return ({stopped:'已停止',starting:'启动中',connecting:'连接中',initializing:'初始化中',running:'运行中',disconnected:'连接断开',stopping:'停止中',error:'异常',opened:'连接建立',closed:'连接关闭',active:'传输启用',inactive:'传输停用',enabled:'报告启用',enabling:'报告启用中',disabled:'报告停用',gi_in_progress:'总召进行中',accepted:'请求已受理',submitted:'已提交',delayed:'请求延迟',completed:'阶段完成',failed:'阶段失败',timed_out:'请求超时',cancelled:'请求取消',encrypted:'TLS 加密已建立',admitted:'中心已接入',capture_started:'记录边界开始',admission_gap:'日志受理存在缺口'})[phase]||phase;}
