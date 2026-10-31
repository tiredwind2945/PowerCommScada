import React from 'react';
import {ArrowRight, DesktopTower, FileText, HardDrives} from '@phosphor-icons/react';
import './quick-setup-flow.css';

/** Describes the data path, not unverified connection or publication status. */
export function QuickSetupFlow() {
  return <div className="pc-setup-flow" aria-label="采集装置、点表、接收端装置">
    {[[DesktopTower, '采集装置', 'IEC 104'], [FileText, '点表文件', '地址与点位'], [HardDrives, '接收端装置', 'UDP 转发']].map(([Icon, title, detail], index) => <React.Fragment key={title}>
      {index > 0 && <ArrowRight className="pc-setup-flow-arrow" size={20} aria-hidden="true"/>}
      <div className="pc-setup-flow-item"><span className="pc-setup-flow-icon"><Icon size={22} aria-hidden="true"/></span><div><strong>{title}</strong><small>{detail}</small></div></div>
    </React.Fragment>)}
  </div>;
}
