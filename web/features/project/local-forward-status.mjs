const saveMessages=new Set(['配置已保存并生效。','配置已保存，正在启动。','配置已保存，运行状态待核验。']);

// A save receipt is only a point-in-time observation. Do not apply a later
// status from another configuration generation to the current save notice.
export function localForwardSaveNotice(message,runtime,generation) {
  if(!saveMessages.has(message))return {message,failure:false};
  if(!runtime)return {message,failure:false};
  if(runtime.state==='unavailable'||runtime.generation!==generation)
    return {message:'配置已保存，运行状态待核验。',failure:false};
  switch(runtime.state) {
    case 'starting':return {message:'配置已保存，正在启动。',failure:false};
    case 'running':return {message:'配置已保存，运行中。',failure:false};
    case 'degraded':return {message:'配置已保存并生效，通道状态可在实时数据中查看。',failure:false};
    case 'stopped':case 'error':return {message:'配置已保存，未运行，请检查运行状态。',failure:true};
    default:return {message:'配置已保存，运行状态待核验。',failure:false};
  }
}

export function localForwardRuntimeTitle(runtime,generation) {
  if(!runtime||runtime.generation!==generation)return '运行状态待核验';
  switch(runtime.state) {
    case 'starting':return '已保存，正在启动';
    case 'running':return '已保存，运行中';
    case 'degraded':return '已保存，运行状态需关注';
    case 'stopped':case 'error':return '已保存，未运行';
    default:return '运行状态待核验';
  }
}
