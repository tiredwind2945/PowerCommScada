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
        let detail='';try{const er=await response.json();detail=typeof er.detail==='string'?er.detail:typeof er.message==='string'?er.message:'';}catch{}
        // A final session re-check is allowed to mask a committed write with
        // 401/403. Don't encourage a second write without reconciliation.
        throw new LocalControlHttpError(messages[response.status]||(!sensitive&&detail)||'操作未完成。',{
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
