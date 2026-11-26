import React from 'react';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';

export function AcquisitionHeader({page,blocked,pointsDisabled,onAcquisition,onPoints,actions}) {
  return <div className="ps-acquisition-header"><nav className="ps-point-tabs pc-tabs" aria-label="采集配置内容">
    <button className="pc-tab" type="button" aria-pressed={page==='acquisition'} disabled={blocked} onClick={onAcquisition}>采集配置</button>
    <button className="pc-tab" type="button" aria-pressed={page==='points'} disabled={pointsDisabled} onClick={onPoints}>采集点维护</button>
  </nav><div hidden={page!=='acquisition'}>{actions}</div></div>;
}

export function AcquisitionAdvancedSettings({business,canOpenEquipment,blocked,stateDisabled,onStateDefaults,onEquipment,onModelling,onDrawings,onStationInfo,onClose}) {
  return <Dialog title="高级配置" onClose={onClose} footer={<button type="button" className="eg-button" onClick={onClose}>关闭</button>}>
    <div className="ps-backup-dialog">
      {onStationInfo&&<section className="ps-advanced-action"><div><h3>站点信息</h3><p>修改变电站名称、电压等级和所在城市。</p></div><button type="button" className="eg-button" disabled={blocked||stateDisabled} onClick={onStationInfo}>站点信息</button></section>}
      <section className="ps-advanced-action"><div><h3>状态含义预设</h3><p>设置采集点的状态文字和含义。</p></div><button type="button" className="eg-button" disabled={stateDisabled} onClick={onStateDefaults}>状态含义预设</button></section>
      {business==='auxiliary'&&canOpenEquipment&&<section className="ps-advanced-action"><div><h3>设备与点位绑定</h3><p>进入站点与设备，维护设备及采集点关联。</p></div><button type="button" className="eg-button" disabled={blocked||stateDisabled} onClick={onEquipment}>设备与点位绑定</button></section>}
      {business==='auxiliary'&&<section className="ps-advanced-action"><div><h3>资料辅助建模</h3><p>从设备资料整理辅控工程模型。</p></div><button type="button" className="eg-button" disabled={blocked} onClick={onModelling}>资料辅助建模</button></section>}
      {business==='auxiliary'&&onDrawings&&<section className="ps-advanced-action"><div><h3>站点平面图</h3><p>选择PDF图纸文件夹，提取轮廓并匹配已有设备位置。</p></div><button type="button" className="eg-button" disabled={blocked} onClick={onDrawings}>图纸生成与设备定位</button></section>}
    </div>
  </Dialog>;
}
