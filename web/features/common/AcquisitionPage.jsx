import React, {useState} from 'react';
import {AcquisitionWorkbench} from './AcquisitionWorkbench.jsx';
import './acquisition-page.css';

// The common page owns navigation and the device/point relationship. Each host
// supplies its existing editors, preserving DTOs, CAS and activation semantics.
export function AcquisitionPage({ready = true, pending = false, editingNotice, renderChannels, renderPoints,
  tools, contextSummary, editResult, description = '选设备，填连接参数，再维护点表和输入绑定。', className = '', headingClassName = ''}) {
  const [totalPoints, setTotalPoints] = useState(false);
  const selectChannel = () => { if (!pending) setTotalPoints(false); };
  const renderDevicePoints = (channelId, channel) => <section className="pc-device-points-host" aria-label={totalPoints ? '工程总点表' : '设备点表'}>
    {(totalPoints || channelId) && ready ? renderPoints({channelId: totalPoints ? undefined : channelId, channel, totalPoints})
      : <p className="pc-point-empty">{ready ? '选中设备后查看所属点表，也可打开工程总点表。' : '选择工程并开始编辑后维护采集配置。'}</p>}
  </section>;
  return <AcquisitionWorkbench className={`pc-acquisition-page ${className}`} headingClassName={headingClassName}
    description={description} contextSummary={contextSummary} editResult={editResult}
    views={[{id:'device',label:'设备点表',disabled:pending || !ready}, {id:'total',label:'工程总点表',disabled:pending || !ready}]}
    activeView={totalPoints ? 'total' : 'device'} onViewChange={id => {if (!pending && ready) setTotalPoints(id === 'total');}}>
    {pending && <p className="pc-channel-hint" role="status">{editingNotice || '请先保存或取消当前表单，再切换设备或点表范围。'}</p>}
    {tools && <details className="pc-acquisition-tools"><summary>资料与点表导入</summary>{tools}</details>}
    {renderChannels({onSelectChannel: selectChannel, renderDevicePoints})}
  </AcquisitionWorkbench>;
}
