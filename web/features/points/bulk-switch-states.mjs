// Preserve the existing per-point authorization and optimistic concurrency checks.
// Stop on the first failed or uncertain write; do not automatically replay it.
export async function saveSwitchStates({client, revisionId, revisionRowVersion, points, zeroIsOpen, openValue='', closedValue='', signal}) {
  const type=points?.[0]?.type;
  if (!Array.isArray(points) || !points.length || points.length > 50 ||
      new Set(points.map(point=>point.id)).size !== points.length ||
      !['single_point','double_point','enumeration'].includes(type) || points.some(point=>point.type!==type))
    throw Error('请选择本页 1～50 个相同类型的状态采集点。');
  if(type!=='enumeration' && typeof zeroIsOpen!=='boolean')throw Error('请先选择状态含义。');
  if(type==='enumeration' && (![openValue,closedValue].every(value=>typeof value==='string' && value.trim()===value && value.length>0 && value.length<=64 && !/[\x00-\x1f\x7f]/.test(value)) || openValue===closedValue))throw Error('请填写不同的有效分合源值。');
  const stateSemantics=type==='single_point'?{schemaVersion:1, falseText:zeroIsOpen?'分':'合', trueText:zeroIsOpen?'合':'分', origin:'manual', ruleVersion:'', category:''}
    :{schemaVersion:2,openValue:type==='double_point'?(zeroIsOpen?'off':'on'):openValue,closedValue:type==='double_point'?(zeroIsOpen?'on':'off'):closedValue,origin:'manual'};
  let version=revisionRowVersion,saved=0;
  for(const point of points) {
    if(signal?.aborted) {const error=Error(`已确认保存 ${saved}/${points.length} 个点位，操作已停止，请重新读取核对。`);error.saved=saved;throw error;}
    try {
      const stored=await client.save(revisionId,version,{...point,stateSemantics},true,signal);
      if(stored?.id!==point.id || Object.keys(stateSemantics).some(key=>stored.stateSemantics?.[key]!==stateSemantics[key])) {
        const error=Error('保存回执不一致，请重新读取核对。');error.status=502;throw error;
      }
      saved++;
      const latest=await client.list(revisionId,{},signal);
      if(BigInt(latest.revisionRowVersion)!==BigInt(version)+1n)throw Error('草稿同时发生其他修改。');
      version=latest.revisionRowVersion;
    } catch(cause) {
      const error=Error(`已确认保存 ${saved}/${points.length} 个点位；操作已停止。${cause.message} 请重新读取核对，未确认请求不会自动重试。`);
      error.status=cause.status;error.saved=saved;throw error;
    }
  }
  return {saved,revisionRowVersion:version};
}
