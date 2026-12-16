// Mirrors ForwardControlCapacity.h. A switch's open/close actions occupy one address.
export const maxForwardControlPoints=2048;
export const maxForwardControlActions=2*maxForwardControlPoints;
export const maxForwardControlRoutes=8192;
export const maxForwardControlChannelModes=256;
export const maxForwardControlEditOperations=256;
export const maxForwardControlRouteBytes=8*1024*1024;
export const forwardControlPointCapacityIssue=`当前工程最多配置 ${maxForwardControlPoints} 个遥控遥调点（同一地址的分合算一个点）。`;
export function fitsForwardControlPoints(rows) {
  return rows.length<=maxForwardControlActions && new Set(rows.map(row=>{
    const p=row.protocolControl??row;
    return [p.channelId,p.ioa,row.action==='setpoint'?50:45].join('/');
  })).size<=maxForwardControlPoints;
}
