export function runtimeFocus(reference,{projectId,activeRevisionId,channels=[],destinations=[]}) {
  if(!reference||reference.projectId!==projectId)return {status:'none'};
  if(reference.revisionId!==activeRevisionId)return {status:'changed',message:'运行版本已变化，请返回运行监控重新选择目标。'};
  const item=reference.destinationId?destinations.find(d=>d.destinationId===reference.destinationId&&d.nodeId===reference.nodeId):channels.find(c=>(c.channelId||c.id)===reference.channelId&&(!c.nodeId||c.nodeId===reference.nodeId));
  return item?{status:'found',item}:{status:'missing',message:'当前草稿中未找到原运行目标，可能已删除或调整；不会自动选择其他对象。'};
}
