import React from 'react';
import './quick-forward-setup.css';

export function QuickForwardSetup({children, business = 'forward'}) {
  return <section className="quick-forward quick-forward--central" aria-label="采集配置">
    <div className="quick-forward-sources">{children}</div>
  </section>;
}
