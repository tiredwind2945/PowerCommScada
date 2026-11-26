// Resolve the destination from the current business and actually mounted
// capabilities. Labels and actions must describe the same destination.
export function runtimeEntry(business, modules) {
  const has = capability => modules?.has(capability);
  if (business === 'forward')
    return has('monitoring') ? {view:'realtime', label:'查看实时数据'} : null;
  if (business === 'auxiliary')
    return has('equipment') ? {view:'screen', label:'进入辅控运行画面'}
      : has('monitoring') ? {view:'realtime', label:'查看实时数据'} : null;
  if (business === 'central' && has('monitoring'))
    return {view:'realtime', label:'查看实时数据'};
  if (has('screens'))
    return {view:'screen', label:business === 'auxiliary' ? '进入辅控运行画面' : '进入运行监控'};
  return has('monitoring') ? {view:'realtime', label:'查看实时数据'} : null;
}

// The navigation hint selects only an exact channel in the freshly authorized
// published directory; it cannot supply a directory key or change revision.
export function publishedRuntimeChannel(directory, target, projectId, revisionId) {
  if (!target || target.projectId !== projectId || target.revisionId !== revisionId
      || directory?.projectId !== projectId || directory.activeRevisionId !== revisionId) return null;
  return directory.channels.find(channel => channel.channelId === target.channelId
    && (!target.nodeId || channel.nodeId === target.nodeId)) || null;
}

// Choosing the root realtime entry opens the same overview in both businesses.
// A publication, point or troubleshooting reference always wins over that default.
export function initialRealtimeOverview(context) {
  if (!['forward','auxiliary'].includes(context.business)) return !!context.overviewRequest;
  if (context.mode === 'history') return false;
  if (context.openPoint || context.publicationTarget || context.runtimeReference) return false;
  return !!context.overviewRequest || !context.refreshVersion;
}
