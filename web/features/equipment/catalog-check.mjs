// Catalogs are bounded, read-only evidence. Partial results never escape a
// failed scan. Each API still performs its own current authorization check.
export async function readEquipmentCheckCatalog({equipment,channels,revisionId,revisionRowVersion,directoryRowVersion,signal}){
  const verifyVersion=body=>{if(body.revisionRowVersion!==revisionRowVersion){const error=new Error('草稿版本已变化，请读取最新目录后重新核验。');error.status=409;throw error;}};
  const read=async(list,collection,cursorKey)=>{
    let cursor='';const all=[];
    for(let page=0;page<40;page++){
      signal?.throwIfAborted();const body=await list(cursor,signal);signal?.throwIfAborted();verifyVersion(body);
      if(!Array.isArray(body[collection])||body[collection].length>50)throw Error('核验目录页大小异常，已清除本轮结果。');
      let previous=cursor;
      for(const row of body[collection]){if(typeof row.id!=='string'||row.id<=previous)throw Error('核验目录分页顺序异常，已清除本轮结果。');previous=row.id;all.push(row);}
      if(body[cursorKey]===null)return all;
      if(!body[collection].length||body[cursorKey]!==previous)throw Error('核验目录分页游标异常，已清除本轮结果。');
      cursor=body[cursorKey];
    }
    throw Error('完整核验每类目录最多扫描 2,000 条（40页）；本轮未形成完整结果。');
  };
  const points=await read((cursor,signal)=>equipment.points(cursor,signal),'points','nextAfterPointId');
  const channelRows=await read((cursor,signal)=>channels.list(revisionId,cursor,signal),'channels','nextAfterChannelId');
  // Recheck all three independently authorized resources after the scan.
  const lastPoints=await equipment.points('',signal);signal?.throwIfAborted();verifyVersion(lastPoints);
  const lastChannels=await channels.list(revisionId,'',signal);signal?.throwIfAborted();verifyVersion(lastChannels);
  const directory=await equipment.draft(signal);signal?.throwIfAborted();verifyVersion(directory);
  if(directory.rowVersion!==directoryRowVersion){const error=new Error('设备目录版本已变化，请读取最新目录后重新核验。');error.status=409;throw error;}
  return {points,channels:channelRows,projectId:directory.projectId,revisionId,revisionRowVersion,directoryRowVersion};
}
