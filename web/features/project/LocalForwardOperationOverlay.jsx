import React, {useEffect,useSyncExternalStore} from 'react';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {currentLocalForwardOperation,subscribeLocalForwardOperation} from './local-forward-operation.mjs';

export function LocalForwardOperationOverlay() {
  const label=useSyncExternalStore(subscribeLocalForwardOperation,currentLocalForwardOperation,()=> '');
  useEffect(()=>{
    if(!label)return;
    const warn=event=>{event.preventDefault();event.returnValue='';};
    window.addEventListener('beforeunload',warn);return()=>window.removeEventListener('beforeunload',warn);
  },[label]);
  return label?<Dialog title={label} busy showClose={false}><p role="status" tabIndex={0}>正在处理配置并确认运行状态，请稍候…</p></Dialog>:null;
}
