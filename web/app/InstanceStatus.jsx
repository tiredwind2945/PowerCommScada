import React, {useEffect, useState} from 'react';
import {businessNames} from './business-context.mjs';
import {readInstanceState, instanceMessages} from './instance-entry.mjs';

export default function InstanceStatus({browser = window, request = fetch}) {
  const [state, setState] = useState(null), [message, setMessage] = useState('');
  useEffect(() => {
    let active = true, timer;
    browser.document.body.dataset.view = 'login';
    async function poll() {
      try {
        const value = await readInstanceState(request);
        if (!active) return;
        setState(value);
        if (value.phase === 'failed') {
          setMessage(instanceMessages[value.code] || '服务启动失败，请检查实例运行日志。');
          if(value.code==='SCADA_PLATFORM_STOPPED')timer=browser.setTimeout(poll,5000);
          return;
        }
        setMessage('');
      } catch {
        // The supervisor hands its listener to the installed business runtime.
        try {
          const response = await request('/api/v1/web/business', {cache:'no-store', credentials:'same-origin'});
          const value = await response.json();
          if (active && response.ok && value.state === 'fixed' && businessNames[value.business] && value.runtimeReady !== false) {
            browser.location.replace('/login'); return;
          }
        } catch {}
      }
      if (active) timer = browser.setTimeout(poll, 800);
    }
    poll();
    return () => {active = false;browser.clearTimeout(timer);};
  }, [browser, request]);
  return <div className="pc-app-shell host-scada"><main className="pc-bootstrap-state" role={message ? 'alert' : 'status'}>
    <h1>{state ? businessNames[state.business] : 'PowerCommSCADA'}</h1>
    <p>{message || '服务正在启动…'}</p>
  </main></div>;
}
