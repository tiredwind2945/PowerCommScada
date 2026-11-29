import {CalculationEditor} from '../../features/calculations/CalculationEditor.jsx';
import React, {useEffect, useState} from 'react';
import {ClockCounterClockwise,ListChecks} from '@phosphor-icons/react';
import {ScadaChannels} from '../../features/channels/ScadaChannels.jsx';
import {ScadaPoints} from '../../features/points/ScadaPoints.jsx';
import {HistorySelectionPage} from '../../features/points/HistorySelectionPage.jsx';
import {ScadaBindings} from '../../features/bindings/ScadaBindings.jsx';
import {AcquisitionPage} from '../../features/common/AcquisitionPage.jsx';
import {configurationResult} from '../../features/common/configuration-results.mjs';

// The host supplies one authoritative project/draft. The adapters retain their
// individual CAS baselines and invalidate each other through the shell callbacks.
export function ScadaAcquisition({context}) {
  const [channelEditing, setChannelEditing] = useState(false);
  const [pointEditing, setPointEditing] = useState(false);
  const [bindingEditing, setBindingEditing] = useState(false);
  const [calculationEditing,setCalculationEditing] = useState(false);
  const [historyOpen,setHistoryOpen]=useState(false);
  const [centralTab,setCentralTab]=useState('history');
  const [historyPending,setHistoryPending]=useState(false);
  const pending = channelEditing || pointEditing || bindingEditing || calculationEditing || historyPending;
  const hasEditingVersion = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(context.channel.revisionId || '');
  useEffect(() => {
    context.onPendingChange?.(pending);
    if (!pending) return undefined;
    const warn = event => {event.preventDefault(); event.returnValue = '';};
    window.addEventListener('beforeunload', warn);
    return () => window.removeEventListener('beforeunload', warn);
  }, [pending, context.onPendingChange]);
  useEffect(() => () => context.onPendingChange?.(false), [context.onPendingChange]);
  if (context.visible===false&&!pending) return null;
  if (context.point.business==='central') return context.historyVisible && context.point.revisionId
    ? <section className="pc-module-page" aria-label="采集点配置"><header className="pc-module-header"><nav className="pc-tabs" aria-label="采集点配置类型">
        <button type="button" className="pc-tab" aria-pressed={centralTab==='history'} disabled={pending||context.inlineLocked} onClick={()=>setCentralTab('history')}><ClockCounterClockwise aria-hidden="true"/>历史记录</button>
        <button type="button" className="pc-tab" aria-pressed={centralTab==='states'} disabled={pending||context.inlineLocked} onClick={()=>setCentralTab('states')}><ListChecks aria-hidden="true"/>点位状态配置</button>
      </nav></header><div className="pc-module-body pc-module-body--inset">{centralTab==='history'
        ? <HistorySelectionPage key={`${context.point.actorUserId}:${context.point.projectId}:${context.point.revisionId}`} context={context.point} onPendingChange={setHistoryPending}/>
        : <ScadaPoints context={{...context.point,editable:context.point.editable&&!context.inlineLocked}} embedded onEditorChange={setPointEditing}/>}</div></section>
    : <section className="pc-module-page" aria-label="历史采集配置"><header className="pc-module-header"><h2>历史采集配置</h2></header>
        <div className="pc-module-body pc-module-body--inset">
          <p role="status">{context.entryLoading?'正在准备编辑版本…':context.chooseDraft?'请选择上方要继续的编辑版本。':!context.point.projectId?'请先选择工程。':context.onStartEditing?'进入工程编辑后可配置留史点和点位状态。':'请核对工程编辑权限或处理当前操作后重试。'}</p>
          {!context.entryLoading&&!context.chooseDraft&&context.onStartEditing&&<button type="button" className="eg-button eg-button-primary" onClick={context.onStartEditing}>开始编辑</button>}
        </div>
      </section>;
  if (historyOpen) return <HistorySelectionPage key={`${context.point.actorUserId}:${context.point.projectId}:${context.point.revisionId}`} context={{...context.point,editable:context.point.editable&&!context.inlineLocked}}
    onBack={()=>setHistoryOpen(false)} onPendingChange={setHistoryPending}/>;
  const historyAction=['central','auxiliary'].includes(context.point.business)&&context.historyVisible&&<button type="button" className="eg-button"
    disabled={pending||context.inlineLocked||!context.point.editable||!context.point.revisionId}
    onClick={()=>setHistoryOpen(true)}>留史点选择</button>;
  if (context.singlePage) return <section aria-label="点位维护">
    <p>这里修改当前工程的点位和输入绑定。保存后仍需发布；重新导入点表时会检查与人工修改的差异。</p>
    {historyAction}
    <ScadaPoints context={{...context.point, editable:context.point.editable && !context.inlineLocked && !bindingEditing}} embedded onEditorChange={setPointEditing}/>
    <details><summary>输入绑定</summary><ScadaBindings context={{...context.binding,editable:context.binding.editable && !context.inlineLocked && !pointEditing}} embedded onEditorChange={setBindingEditing}/></details>
    <button type="button" disabled={pending || context.inlineLocked || !context.point.editable} onClick={context.onPublish}>检查并发布已保存的点位修改</button>
  </section>;
  return <AcquisitionPage className="pc-acquisition-management" headingClassName="eg-page-heading"
    ready={hasEditingVersion} pending={pending} editingNotice={context.editingNotice}
    contextSummary={`工程 ${context.channel.projectId || '未选择'} · ${hasEditingVersion?'编辑版本 '+context.channel.revisionId:'未选择编辑版本'}`}
    editResult={hasEditingVersion?configurationResult(pending?'buffered':'draftPersisted',{revision:context.channel.revisionId}):undefined}
    renderChannels={({onSelectChannel, renderDevicePoints}) => <ScadaChannels context={context.channel} acquisition
      scopeLocked={pointEditing || bindingEditing || calculationEditing} onSelectChannel={onSelectChannel}
      onEditorChange={setChannelEditing} renderDevicePoints={renderDevicePoints}/>}
    renderPoints={({channelId, channel, totalPoints}) => <>
      {historyAction}
      {channel?.protocol === 'iec61850' && !totalPoints && <p className="pc-point-hint">此设备的 MMS 输入由高级运行模型配置。以下按通道筛选仅查询 IEC104 引用；MMS 逻辑点请在工程总点表核对。</p>}
      <ScadaPoints key={channelId || 'total'} context={{...context.point, editable: context.point.editable && !channelEditing && !bindingEditing && !calculationEditing}} embedded fixedChannelId={channelId} onEditorChange={setPointEditing}/>
      {totalPoints && <CalculationEditor context={{...context.point, visible:context.point.visible!==false, editable:context.point.editable && !channelEditing && !bindingEditing && !pointEditing, actorUserId:context.point.actorUserId || context.channel.actorUserId, onPendingChange:setCalculationEditing}}/>}
      <details className="pc-acquisition-bindings eg-advanced"><summary>维护已有逻辑点的 IEC104 输入绑定</summary><ScadaBindings key={channelId || 'total'} context={{...context.binding, editable: context.binding.editable && !channelEditing && !pointEditing && !calculationEditing}} embedded fixedChannelId={channelId} onEditorChange={setBindingEditing}/></details>
    </>}/>
}
