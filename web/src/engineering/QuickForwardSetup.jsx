import React from 'react';
import './quick-forward-setup.css';

export function QuickForwardSetup({children}) {
  return <section className="quick-forward" aria-label="采集转发工程设置">
    <div className="quick-forward-sources">{children}</div>
  </section>;
}
