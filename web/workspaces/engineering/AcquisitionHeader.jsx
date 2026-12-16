import React,{useState} from 'react';
import {ListChecks,Plugs} from '@phosphor-icons/react';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {HelpTooltip} from '../../shared/ui/Tooltip.jsx';

export function AcquisitionHeader({page,blocked,pointsDisabled,onAcquisition,onPoints,actions,pointActions}) {
  return <div className="ps-acquisition-header pc-module-header pc-module-header--sticky"><nav className="ps-point-tabs pc-tabs" aria-label="采集配置内容">
    <button className="pc-tab" type="button" aria-pressed={page==='acquisition'} disabled={blocked} onClick={onAcquisition}><Plugs aria-hidden="true"/>采集配置</button>
    <button className="pc-tab" type="button" aria-pressed={page==='points'} disabled={pointsDisabled} onClick={onPoints}><ListChecks aria-hidden="true"/>采集点维护</button>
  </nav><div hidden={page!=='acquisition'}>{actions}</div>
    {page==='points'&&pointActions&&<div className="ps-channel-toolbar-actions ps-point-header-actions">{pointActions}</div>}
  </div>;
}

export function AcquisitionAdvancedSettings({business,blocked,stateDisabled,onStateDefaults,onStationInfo,historyRecordingEnabled=false,onHistoryRecordingChange,historyRetentionDays=1095,historyAutoCleanupEnabled=false,onHistoryRetentionDays,editingRequired=false,onEditHistory,onClose,localSettings}) {
  const [days,setDays]=useState(String(historyRetentionDays)),[error,setError]=useState('');
  const [automatic,setAutomatic]=useState(historyAutoCleanupEnabled);
  function applyRetention(){
    const value=Number(days);
    if(!/^\d+$/.test(days)||!Number.isInteger(value)||value<1||value>36500){setError('请输入 1～36500 之间的整数天数。');return;}
    onHistoryRetentionDays(value,automatic);onClose();
  }
  return <Dialog title="高级配置" onClose={onClose} footer={<button type="button" className="eg-button" onClick={onClose}>关闭</button>}>
    <div className="ps-backup-dialog">
      {localSettings}
      {editingRequired&&<p>选择下方配置后，可继续已有草稿或创建编辑版本。</p>}
      {onStationInfo&&<section className="ps-advanced-action"><div><h3>站点信息</h3><p>修改变电站名称、电压等级和所在城市。</p></div><button type="button" className="eg-button" disabled={blocked||stateDisabled} onClick={onStationInfo}>站点信息</button></section>}
      <section className="ps-advanced-action"><div><h3>状态含义预设</h3><p>设置采集点的状态文字和含义。</p></div><button type="button" className="eg-button" disabled={blocked||stateDisabled} onClick={onStateDefaults}>状态含义预设</button></section>
      {business==='auxiliary'&&onHistoryRecordingChange&&<section className="ps-advanced-action">
        <div><h3>留史</h3><p>{editingRequired?'进入工程编辑后设置留史。':historyRecordingEnabled?'已开启。按已选点的策略记录历史。':'已关闭。开启并发布后记录已选点的历史。'}</p></div>
        <button type="button" className="eg-button" disabled={blocked||(editingRequired?!onEditHistory:stateDisabled)}
          onClick={editingRequired?onEditHistory:()=>{onHistoryRecordingChange(!historyRecordingEnabled);onClose();}}>
          {editingRequired?'设置留史':historyRecordingEnabled?'关闭留史':'开启留史'}
        </button>
      </section>}
      {business!=='forward'&&onHistoryRetentionDays&&(editingRequired?<section className="ps-advanced-action"><div><h3>历史数据保存期限</h3><p>进入工程编辑后设置保存期限和自动清理。</p></div><button type="button" className="eg-button" disabled={blocked||!onEditHistory} onClick={onEditHistory}>设置保存期限</button></section>:<section className="ps-advanced-action ps-history-retention"><div><div className="ps-retention-label"><label htmlFor="history-retention-days">历史数据保存期限</label><HelpTooltip label="历史数据保存期限说明" content="适用于采集和计算历史。开启自动清理并发布后，后台会分批永久删除超过保存期限的数据。"/></div><div className="ps-retention-days"><input id="history-retention-days" type="number" min="1" max="36500" step="1" value={days} disabled={blocked||stateDisabled} aria-invalid={!!error} aria-describedby={error?'history-retention-error':undefined} onChange={event=>{setDays(event.target.value);setError('');}}/><span>天</span></div>
        <label className="ps-retention-toggle"><input type="checkbox" checked={automatic} disabled={blocked||stateDisabled} onChange={event=>setAutomatic(event.target.checked)}/>自动清理过期历史</label>
        {error&&<p id="history-retention-error" role="alert">{error}</p>}</div><button type="button" className="eg-button" disabled={blocked||stateDisabled||(days===String(historyRetentionDays)&&automatic===historyAutoCleanupEnabled)} onClick={applyRetention}>确定</button></section>)}
    </div>
  </Dialog>;
}
