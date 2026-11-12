import React from 'react';
import './quick-forward-setup.css';

export function QuickForwardSetup({children, business = 'forward'}) {
  return <section className={`quick-forward${business === 'central' ? ' quick-forward--central' : ''}`} aria-label={business === 'central' ? '集控采集配置' : '采集转发工程设置'}>
    <div className="quick-forward-sources">{children}</div>
  </section>;
}
