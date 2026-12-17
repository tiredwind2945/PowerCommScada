// IDs are checked against the server's versioned catalog by the contract tests.
export const auditCategoryNames=Object.freeze({operation:'操作',event:'事件',security:'权限与安全',performance:'性能',network:'网络与协议',system:'系统与服务'});
export const auditLevelNames=Object.freeze({info:'信息',warning:'警示',error:'错误'});
export const validAuditLevelFilter=value=>value==='abnormal'||Object.hasOwn(auditLevelNames,value);
export const matchesAuditLevel=(row,level)=>level==='abnormal'
  ? ['warning','error'].includes(row.level)||row.action==='forward.connection.observed'&&row.details?.phase==='disconnected'
  : row.level===level;
export const validAuditCategories=value=>Array.isArray(value)&&value.length>0&&value.length<=6&&new Set(value).size===value.length&&value.every(key=>Object.hasOwn(auditCategoryNames,key));
export function performanceWindows(rows){
  const fields=['meanDurationMs','maxDurationMs','p50UpperMs','p95UpperMs','p99UpperMs','windowDurationMs'];
  return rows.filter(row=>row.action==='performance.http.window').flatMap(row=>{
    const d=row.details||{};
    if(typeof row.auditId!=='string'||!/^[1-9][0-9]{0,19}$/.test(row.auditId)||BigInt(row.auditId)>18446744073709551615n||!/^([1-9][0-9]{0,6})$/.test(d.requestCount)||BigInt(d.requestCount)>1000000n||fields.some(k=>!Number.isInteger(d[k])||d[k]<0||d[k]>86400000)
      ||['errorCount','deniedCount','slowCount','suppressedCount','durationCappedCount','excludedCount'].some(k=>typeof d[k]!=='string'||!/^(0|[1-9][0-9]{0,19})$/.test(d[k])||BigInt(d[k])>18446744073709551615n)
      ||d.meanDurationMs>d.maxDurationMs||d.p50UpperMs>d.p95UpperMs||d.p95UpperMs>d.p99UpperMs
      ||!['windowStartedAt','windowEndedAt'].every(k=>typeof d[k]==='string'&&d[k].endsWith('Z')&&Number.isFinite(Date.parse(d[k])))
      ||['errorCount','deniedCount','slowCount','durationCappedCount'].some(k=>BigInt(d[k])>BigInt(d.requestCount))||BigInt(d.suppressedCount)>BigInt(d.slowCount))return [];
    return [{...d,sequence:row.auditId,id:row.stableId||row.auditId,sourceId:row.context?.sourceId||'',start:Date.parse(d.windowStartedAt),end:Date.parse(d.windowEndedAt)}];
  }).sort((a,b)=>BigInt(a.sequence)<BigInt(b.sequence)?-1:BigInt(a.sequence)>BigInt(b.sequence)?1:0);
}
export const performanceClockGap=point=>point.end<point.start||Math.abs(point.end-point.start-point.windowDurationMs)>2000;
export function performanceSegments(windows){
  const segments=[];let previous=null;
  for(const point of windows){
    if(performanceClockGap(point)){previous=null;continue;}
    if(!previous||!point.sourceId||point.sourceId!==previous.sourceId||point.start<previous.end||point.start-previous.end>2000)segments.push([point]);
    else segments.at(-1).push(point);
    previous=point;
  }
  return segments;
}
