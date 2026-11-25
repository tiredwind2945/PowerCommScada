import React, {useEffect, useMemo, useRef, useState} from 'react';
import {LoginForm} from './AppShell.jsx';
import {createHostClient, createRequestScope} from './host-client.mjs';
import {createInstanceEntry, instanceMessages} from './instance-entry.mjs';

export default function InstanceSetup({registry, browser = window, request = fetch}) {
  const [state, setState] = useState(null), [busy, setBusy] = useState(false), [message, setMessage] = useState('');
  const active = useRef(true);
  const scope = useMemo(createRequestScope, []);
  const entry = useMemo(() => {
    const client = createHostClient(registry, {transport:request, scope});
    return createInstanceEntry({request,
      token:browser.document.querySelector('meta[name="powercomm-instance-token"]')?.content,
      authenticate:client.login, operationId:() => browser.crypto.randomUUID(),
      active:() => active.current, onState:value => setState(value)});
  }, [registry, browser, request, scope]);
  useEffect(() => {
    active.current = true;
    browser.document.body.dataset.view = 'login';
    entry.read().then(async value => {
      if (!active.current) return;
      if (value.phase === 'failed') setMessage(instanceMessages[value.code] || '启动失败，请检查实例运行日志后重试。');
      else if (value.version !== '0') {
        setBusy(true); await entry.wait(value.business);
        if (active.current) browser.location.replace('/login');
      }
    }).catch(error => {if (active.current) {setMessage(error.message);setBusy(false);}});
    return () => {active.current = false;scope.advance();};
  }, [entry, browser, scope]);
  const login = async values => {
    setBusy(true); setMessage('');
    try {
      await entry.login(values);
      if (active.current) browser.location.replace('/workspaces');
    } catch (error) {
      if (active.current) {setMessage(error.message || '无法连接服务。');setBusy(false);}
    }
  };
  const businessSetting = state && state.version !== '0'
    ? {state:'fixed', business:state.business, reselectable:false}
    : {state:'unconfigured', business:null};
  return <div className="pc-app-shell host-scada" data-host-kind="scada"><main>
    <LoginForm businessSetting={businessSetting} busy={busy || !state} message={message} onSubmit={login}/>
  </main></div>;
}
