import React,{useState} from 'react';
import {ListChecks,Plugs} from '@phosphor-icons/react';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {HelpTooltip} from '../../shared/ui/Tooltip.jsx';

export function AcquisitionHeader({page,blocked,pointsDisabled,onAcquisition,onPoints,actions}) {
  return <div className="ps-acquisition-header pc-module-header pc-module-header--sticky"><nav className="ps-point-tabs pc-tabs" aria-label="采集配置内容">
    <button className="pc-tab" type="button" aria-pressed={page==='acquisition'} disabled={blocked} onClick={onAcquisition}><Plugs aria-hidden="true"/>采集配置</button>
    <button className="pc-tab" type="button" aria-pressed={page==='points'} disabled={pointsDisabled} onClick={onPoints}><ListChecks aria-hidden="true"/>采集点维护</button>
  </nav><div hidden={page!=='acquisition'}>{actions}</div></div>;
}

export function AcquisitionAdvancedSettings({business,blocked,stateDisabled,onStateDefaults,onStationInfo,historyRetentionDays=1095,onHistoryRetentionDays,editingRequired=false,onEditHistory,onClose}) {
  const [days,setDays]=useState(String(historyRetentionDays)),[error,setError]=useState('');
  function applyRetention(){
    const value=Number(days);
    if(!/^\d+$/.test(days)||!Number.isInteger(value)||value<1||value>36500){setError('请输入 1～36500 之间的整数天数。');return;}
    onHistoryRetentionDays(value);onClose();
  }
  return <Dialog title="高级配置" onClose={onClose} footer={<button type="button" className="eg-button" onClick={onClose}>关闭</button>}>
    <div className="ps-backup-dialog">
      {editingRequired&&<p>选择下方配置后，可继续已有草稿或创建编辑版本。</p>}
      {onStationInfo&&<section className="ps-advanced-action"><div><h3>站点信息</h3><p>修改变电站名称、电压等级和所在城市。</p></div><button type="button" className="eg-button" disabled={blocked||stateDisabled} onClick={onStationInfo}>站点信息</button></section>}
      <section className="ps-advanced-action"><div><h3>状态含义预设</h3><p>设置采集点的状态文字和含义。</p></div><button type="button" className="eg-button" disabled={blocked||stateDisabled} onClick={onStateDefaults}>状态含义预设</button></section>
      {business!=='forward'&&onHistoryRetentionDays&&(editingRequired?<section className="ps-advanced-action"><div><h3>历史数据保存期限</h3><p>进入工程编辑后设置保存天数。</p></div><button type="button" className="eg-button" disabled={blocked||!onEditHistory} onClick={onEditHistory}>设置保存期限</button></section>:<section className="ps-advanced-action ps-history-retention"><div><div className="ps-retention-label"><label htmlFor="history-retention-days">历史数据保存期限</label><HelpTooltip label="历史数据保存期限说明" content="适用于当前工程的采集和计算历史，随工程保存并生效。设置期限不会立即删除数据。"/></div><div className="ps-retention-days"><input id="history-retention-days" type="number" min="1" max="36500" step="1" value={days} disabled={blocked||stateDisabled} aria-invalid={!!error} aria-describedby={error?'history-retention-error':undefined} onChange={event=>{setDays(event.target.value);setError('');}}/><span>天</span></div>{error&&<p id="history-retention-error" role="alert">{error}</p>}</div><button type="button" className="eg-button" disabled={blocked||stateDisabled||days===String(historyRetentionDays)} onClick={applyRetention}>确定</button></section>)}
    </div>
  </Dialog>;
}
