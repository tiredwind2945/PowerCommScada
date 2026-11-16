import React from 'react';
import './quick-forward-setup.css';

export function QuickForwardSetup({children, actions, business = 'forward'}) {
  return <section className="quick-forward quick-forward--central" aria-label="采集配置">
    <div className="quick-forward-sources">{children}</div>
    {actions && <div className="ps-acquisition-actions" role="group" aria-label="采集配置操作">{actions}</div>}
  </section>;
}
