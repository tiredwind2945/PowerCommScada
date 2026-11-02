import React from 'react';
import {Field, Icon} from '../../shared/ui/engineering-ui.jsx';

const protocolLabel = protocol => ({iec104: 'IEC104', iec61850: 'IEC61850 MMS'}[protocol] || protocol || '—');
const shown = value => value === undefined || value === null || value === '' ? '—' : String(value);

// This read view exposes the stored channel fields. Editing continues through
// the shared ChannelEditor and the authoritative draft client.
export function AcquisitionConnection({channel, published = false}) {
  if (!channel) return null;
  const settings = channel.settings || {};
  const mms = channel.protocol === 'iec61850';
  return <>
    <div className="eg-form-grid eg-config-basics">
      <Field label="采集通道 ID"><input className="eg-mono" value={channel.id} readOnly/></Field>
      <Field label="通信协议"><input value={protocolLabel(channel.protocol)} readOnly/></Field>
      <Field label="设备地址"><input value={mms ? '高级运行模型配置' : shown(settings.remoteAddress)} readOnly/></Field>
      <Field label="端口"><input value={shown(settings.port)} readOnly/></Field>
      <Field label="公共地址"><input value={shown(settings.commonAddress)} readOnly/></Field>
    </div>
    <div className="eg-connection-options">
      <details className="eg-advanced">
        <summary><span><Icon name="gear"/>高级设置</span><Icon name="down" size={16}/></summary>
        <div className="eg-advanced-content">
          <div className="eg-form-grid eg-two-columns">
            <Field label="负责节点 ID"><input className="eg-mono" value={shown(channel.nodeId)} readOnly/></Field>
            <Field label="通道记录版本"><input value={shown(channel.rowVersion)} readOnly/></Field>
            {!mms && <>
              <Field label="本地绑定地址"><input value={shown(settings.localAddress)} readOnly/></Field>
              <Field label="站点时区"><input value={shown(settings.stationTimeZone)} readOnly/></Field>
              <Field label="重连间隔（毫秒）"><input value={shown(settings.reconnectIntervalMs)} readOnly/></Field>
              <Field label="自动重连"><input value={settings.autoReconnect ? '启用' : '禁用'} readOnly/></Field>
              <Field label="连接后总召"><input value={settings.automaticGeneralInterrogation ? '启用' : '禁用'} readOnly/></Field>
            </>}
          </div>
          {mms && <p className="eg-editor-note">MMS 连接、报告订阅和 SCL 资源在高级运行模型工件中核验。</p>}
        </div>
      </details>
      <p className="eg-connection-footer eg-connection-note">{published ? '以上为中心已发布参数；连接与节点实际生效状态另行核验。' : '保存的配置，发布后生效。'}</p>
    </div>
  </>;
}
