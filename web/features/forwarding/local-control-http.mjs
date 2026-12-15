export class LocalControlHttpError extends Error {
  constructor(message,{status=0,unknown=false}={}){super(message);this.status=status;this.unknown=unknown;}
}
export function createLocalControlRequest({endpoint,csrfToken,fetchImpl=globalThis.fetch,timeoutMs=15000}={}) {
  return async function request(part='',body,signal,{sensitive=false}={}){
    const writes=body!==undefined;
    if(writes&&!csrfToken)throw new LocalControlHttpError('会话保护信息缺失，请重新登录。');
    const control=new AbortController();
    const abort=()=>control.abort(signal?.reason);
    if(signal?.aborted)abort();
    else signal?.addEventListener('abort',abort,{once:true});
    const timer=setTimeout(()=>control.abort(new DOMException('控制配置请求超时。','TimeoutError')),timeoutMs);
    try{
      let response;
      try{
        response=await fetchImpl(endpoint+part,{method:writes?'POST':'GET',credentials:'same-origin',cache:'no-store',
          headers:{Accept:'application/json',...(writes?{'Content-Type':'application/json','X-CSRF-Token':csrfToken}:{})},
          ...(writes?{body:JSON.stringify(body)}:{}),signal:control.signal});
      }catch{
        if(signal?.aborted)throw signal.reason;
        throw new LocalControlHttpError(control.signal.aborted?'控制配置请求超时。':'无法连接控制配置服务。',{unknown:writes});
      }
      if(!response.ok){
        const messages={401:'登录已失效，请重新登录。',403:'没有当前操作的权限。',404:'此实例尚未提供该功能，或还没有可读取的数据。',
          409:'配置或草稿已变化，请重新读取后核对。',413:'备份包超过可导入大小。'};
        const acquisition={CONTROL_TARGETS_REFERENCED:'此点仍被转发配置引用，请先移除相应草稿、发布或回退版本中的映射。',
          CONTROL_TARGETS_LEGACY_READ_ONLY:'此点有独立审批、联锁或高级配置，只能在此查看。',
          CONTROL_TARGETS_DUPLICATE_ADDRESS:'此命令地址与同通道的控制点冲突。',
          CONTROL_TARGETS_INVALID:'请核对命令地址、关联点、遥调量程及反馈点。两个遥测点必须不同且单位一致。',
          CONTROL_TARGET_CATALOG_STALE:'控制点目录与采集配置版本不一致，请先核对目录。'};
        let detail='',code='';try{const er=await response.json();code=er.code;detail=typeof er.detail==='string'?er.detail:typeof er.message==='string'?er.message:'';}catch{}
        // A final session re-check is allowed to mask a committed write with
        // 401/403. Don't encourage a second write without reconciliation.
        throw new LocalControlHttpError(acquisition[code]||messages[response.status]||(!sensitive&&detail)||'操作未完成。',{
          status:response.status,unknown:writes&&(response.status>=500||response.status===401||response.status===403)});
      }
      try {
        return await response.json();
      }catch{throw new LocalControlHttpError('控制配置服务响应无效。',{status:response.status,unknown:writes});}
    }finally{
      clearTimeout(timer);
      signal?.removeEventListener('abort',abort);
    }
  };
}
