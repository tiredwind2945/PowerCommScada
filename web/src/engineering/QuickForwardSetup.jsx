import React from 'react';
import './quick-forward-setup.css';

export function QuickForwardSetup({children}) {
  return <section className="quick-forward" aria-label="采集转发工程设置">
    <div className="quick-forward-sources">{children}</div>
    <details className="quick-forward-more"><summary>协议与点号说明</summary>
      <p>当前采用 IEC 104 采集、UDP 点值转发。默认采集端口 2404、公共地址 1，接收端口 9300、站号 0，均可在高级设置修改。</p>
      <p>优先使用点表中的监控索引；缺失时从 1 分配未占用的索引。修改工程保留已有点位和索引，请与装置及接收端资料核对。</p>
    </details>
  </section>;
}
