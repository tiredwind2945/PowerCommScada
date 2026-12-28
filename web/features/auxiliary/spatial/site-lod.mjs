// A distance of one means the fitted overview for the current viewport.
// Keep the previous automatic level in the dead band, even during a download.
export function automaticLevel(previous,ratio){
  if(ratio<=.62)return 'detail';
  if(ratio>=.84)return 'far';
  return previous;
}

// One controller per selected scene. A pending replacement never takes down
// the visible geometry unless the server withdraws access or the revision.
export function siteLevels({asset,signal,load,display,onState,onInvalid}){
  let mode='auto',automatic='far',displayed='',pending,target='',failure='';
  const notify=()=>onState({mode,displayed,target,failure,loading:!!pending});
  signal.addEventListener('abort',()=>pending?.abort(),{once:true});
  async function sync(retry=false){
    if(signal.aborted)return;
    const next=!asset?.far?'detail':mode==='auto'?automatic:mode;
    if(!retry&&next===target){notify();return;}
    pending?.abort();pending=null;
    target=next;failure='';
    if(displayed===target){notify();return;}
    const request=new AbortController();
    pending=request;
    notify();
    try{
      const bytes=await load(next==='far'?asset.far:asset,{signal:request.signal});
      request.signal.throwIfAborted();
      await display(bytes,request.signal);
      request.signal.throwIfAborted();
      displayed=next;
    }catch(error){
      if(request.signal.aborted)return;
      if([401,403,404,409,410,412].includes(error?.status)){
        onInvalid(error);return;
      }
      failure=error?.message||'无法加载现场模型。';
    }finally{
      if(!request.signal.aborted){pending=null;notify();}
    }
  }
  return {
    open:()=>sync(true),
    mode(value){mode=value;return sync();},
    distance(ratio){
      const next=automaticLevel(automatic,ratio);
      if(next===automatic||!asset?.far)return;
      automatic=next;
      if(mode==='auto')return sync();
    },
  };
}
