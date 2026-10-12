import React, {useCallback, useEffect, useState} from 'react';
import {ScadaChannels} from '../channels/ScadaChannels.jsx';
import {ScadaPoints} from '../points/ScadaPoints.jsx';
import {Icon} from '../common/engineering-ui.jsx';
import {ScadaBindings} from '../bindings/ScadaBindings.jsx';

// The host supplies one authoritative project/draft. The adapters retain their
// individual CAS baselines and invalidate each other through the shell callbacks.
export function ScadaAcquisition({context}) {
  const [totalPoints, setTotalPoints] = useState(false);
  const [channelEditing, setChannelEditing] = useState(false);
  const [pointEditing, setPointEditing] = useState(false);
  const [bindingEditing, setBindingEditing] = useState(false);
  const pending = channelEditing || pointEditing || bindingEditing;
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
  return <div className="pc-acquisition-management">
    <div className="pc-acquisition-heading eg-page-heading"><div><h2>采集配置</h2><p>选设备，填连接参数，再录入点表。</p></div><button type="button" className="eg-button eg-button-secondary" disabled={pending || !hasEditingVersion} onClick={()=>setTotalPoints(value=>!value)}><Icon name="points"/>{totalPoints ? '返回设备点表' : '工程总点表'}</button></div>
    {pending && <p className="pc-channel-hint" role="status">{context.editingNotice || '请先保存或取消当前编辑，再切换设备、工程或编辑版本。'}</p>}
    <ScadaChannels context={context.channel} acquisition scopeLocked={pointEditing || bindingEditing} onSelectChannel={selectChannel} onEditorChange={setChannelEditing}
      renderDevicePoints={(channelId, channel) => <div className="pc-device-points-host" aria-label={totalPoints ? '工程总点表' : '设备点表'}>
        {totalPoints || channelId ? <>
          {channel?.protocol === 'iec61850' && !totalPoints && <p className="pc-point-hint">此设备的 MMS 输入由高级运行模型配置。以下按通道筛选仅查询 IEC104 引用；MMS 逻辑点请在工程总点表核对。</p>}
          <ScadaPoints key={totalPoints ? 'total' : channelId} context={{...context.point, editable: context.point.editable && !channelEditing && !bindingEditing}} embedded fixedChannelId={totalPoints ? undefined : channelId} onEditorChange={setPointEditing}/>
          <details className="pc-acquisition-bindings eg-advanced"><summary>维护已有逻辑点的 IEC104 输入绑定</summary><ScadaBindings key={totalPoints ? 'total' : channelId} context={{...context.binding, editable: context.binding.editable && !channelEditing && !pointEditing}} embedded fixedChannelId={totalPoints ? undefined : channelId} onEditorChange={setBindingEditing}/></details>
        </> : hasEditingVersion && <p className="pc-point-empty">选中采集设备后查看点表，也可打开工程总点表。</p>}
      </div>}/>
  </div>;
}
