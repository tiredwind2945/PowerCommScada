import {CalculationEditor} from '../../features/calculations/CalculationEditor.jsx';
import React, {useCallback, useEffect, useState} from 'react';
import {ScadaChannels} from '../channels/ScadaChannels.jsx';
import {ScadaPoints} from '../points/ScadaPoints.jsx';
import {ScadaBindings} from '../bindings/ScadaBindings.jsx';
import {AcquisitionWorkbench} from '../../features/common/AcquisitionWorkbench.jsx';
import {configurationResult} from '../../features/common/configuration-results.mjs';

// The host supplies one authoritative project/draft. The adapters retain their
// individual CAS baselines and invalidate each other through the shell callbacks.
export function ScadaAcquisition({context}) {
  const [totalPoints, setTotalPoints] = useState(false);
  const [channelEditing, setChannelEditing] = useState(false);
  const [pointEditing, setPointEditing] = useState(false);
  const [bindingEditing, setBindingEditing] = useState(false);
  const [calculationEditing,setCalculationEditing] = useState(false);
  const pending = channelEditing || pointEditing || bindingEditing || calculationEditing;
  const hasEditingVersion = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(context.channel.revisionId || '');
  const selectChannel = useCallback(() => setTotalPoints(false), []);
  useEffect(() => {
    context.onPendingChange?.(pending);
    if (!pending) return undefined;
    const warn = event => {event.preventDefault(); event.returnValue = '';};
    window.addEventListener('beforeunload', warn);
    return () => window.removeEventListener('beforeunload', warn);
  }, [pending, context.onPendingChange]);
  useEffect(() => () => context.onPendingChange?.(false), [context.onPendingChange]);
  return <AcquisitionWorkbench className="pc-acquisition-management" headingClassName="eg-page-heading"
    description="选设备，填连接参数，再录入点表。"
    views={[{id:'device',label:'设备点表',disabled:pending||!hasEditingVersion}, {id:'total',label:'工程总点表',disabled:pending||!hasEditingVersion}]}
    activeView={totalPoints?'total':'device'} onViewChange={id=>setTotalPoints(id==='total')}
    contextSummary={`工程 ${context.channel.projectId || '未选择'} · ${hasEditingVersion?'编辑版本 '+context.channel.revisionId:'未选择编辑版本'}`}
    editResult={hasEditingVersion?configurationResult(pending?'buffered':'draftPersisted',{revision:context.channel.revisionId}):undefined}>
    {pending && <p className="pc-channel-hint" role="status">{context.editingNotice || '请先保存或取消当前编辑，再切换设备、工程或编辑版本。'}</p>}
    <ScadaChannels context={context.channel} acquisition scopeLocked={pointEditing || bindingEditing || calculationEditing} onSelectChannel={selectChannel} onEditorChange={setChannelEditing}
      renderDevicePoints={(channelId, channel) => <div className="pc-device-points-host" aria-label={totalPoints ? '工程总点表' : '设备点表'}>
        {totalPoints || channelId ? <>
          {channel?.protocol === 'iec61850' && !totalPoints && <p className="pc-point-hint">此设备的 MMS 输入由高级运行模型配置。以下按通道筛选仅查询 IEC104 引用；MMS 逻辑点请在工程总点表核对。</p>}
          <ScadaPoints key={totalPoints ? 'total' : channelId} context={{...context.point, editable: context.point.editable && !channelEditing && !bindingEditing && !calculationEditing}} embedded fixedChannelId={totalPoints ? undefined : channelId} onEditorChange={setPointEditing}/>
          {totalPoints && <CalculationEditor context={{...context.point, visible:context.point.visible!==false, editable:context.point.editable && !channelEditing && !bindingEditing && !pointEditing, actorUserId:context.point.actorUserId || context.channel.actorUserId, onPendingChange:setCalculationEditing}}/>}
          <details className="pc-acquisition-bindings eg-advanced"><summary>维护已有逻辑点的 IEC104 输入绑定</summary><ScadaBindings key={totalPoints ? 'total' : channelId} context={{...context.binding, editable: context.binding.editable && !channelEditing && !pointEditing}} embedded fixedChannelId={totalPoints ? undefined : channelId} onEditorChange={setBindingEditing}/></details>
        </> : hasEditingVersion && <p className="pc-point-empty">选中采集设备后查看点表，也可打开工程总点表。</p>}
      </div>}/>
  </AcquisitionWorkbench>;
}
