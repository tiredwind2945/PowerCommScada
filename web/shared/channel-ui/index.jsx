import React, {useState} from 'react';
import {endpointOf, validateClient} from './model.mjs';
import './style.css';

export function ChannelList({channels, selectedId, onSelect, actions, emptyText = '暂无通道', loading = false, columns = []}) {
  return <div className="pc-channel-table-scroll"><table className="pc-channel-table"><thead><tr>{['通道', '协议 / 方向', '节点', '通信地址', '配置', '状态', ...columns.map(column => column.label), '操作'].map(label => <th key={label}>{label}</th>)}</tr></thead><tbody>
    {channels.map(channel => <tr key={channel.id} className={selectedId === channel.id ? 'pc-selected' : ''}>
      <td><button className="pc-channel-link" onClick={() => onSelect(channel.id)}>{channel.name || channel.id}</button>{channel.name && channel.name !== channel.id && <small>{channel.id}</small>}</td>
      <td>{channel.protocol || '—'}<small>{channel.roleLabel || '—'}</small></td><td>{channel.nodeId || '本地'}</td>
      <td className="pc-channel-address">{channel.endpoint || endpointOf(channel.settings)}</td><td><span className={`pc-channel-badge ${channel.enabled ? 'pc-enabled' : ''}`}>{channel.enabled ? '启用' : '禁用'}</span></td>
      <td>{channel.statusLabel || '草稿 · 未发布'}</td>{columns.map(column => <td key={column.label}>{column.render(channel)}</td>)}<td><button className="pc-channel-button" onClick={() => onSelect(channel.id)}>详情</button>{actions?.(channel)}</td>
    </tr>)}
  </tbody></table>{!channels.length && <p className="pc-channel-empty">{loading ? '正在读取通道…' : emptyText}</p>}</div>;
}

export function ChannelDetail({channel, children}) {
  if (!channel) return null;
  return <section className="pc-channel-detail" aria-label="通道详情"><div className="pc-channel-heading"><div><small>CHANNEL DETAIL</small><h3>{channel.name || channel.id}</h3></div><span className="pc-channel-badge">{channel.protocol}</span></div>
    <dl>{[['稳定 ID',channel.id],['负责节点',channel.nodeId || '本地'],['方向',channel.roleLabel],['通信地址',channel.endpoint || endpointOf(channel.settings)],['配置',channel.enabled ? '启用' : '禁用'],['状态',channel.statusLabel || '草稿 · 未发布'],['记录版本',channel.rowVersion]].filter(([,value])=>value != null).map(([label,value])=><div key={label}><dt>{label}</dt><dd>{String(value)}</dd></div>)}</dl>
    {children}
  </section>;
}

export function Iec104Fields({value, onChange, disabled = false, maximumCommonAddress = 65535, server = false, basicOnly = false, advancedOnly = false, prefix = 'draft-channel'}) {
  const change = (key, type) => event => onChange({...value, [key]: type === 'checkbox' ? event.target.checked : type === 'number' && event.target.value !== '' ? Number(event.target.value) : event.target.value});
  const field = (key,label,type='text',props={}) => <label key={key} htmlFor={`${prefix}-${key}`}><span>{label}</span><input id={`${prefix}-${key}`} type={type} value={value[key] ?? ''} disabled={disabled} onChange={change(key,type)} maxLength={type==='text'?128:undefined} {...props}/></label>;
  const check = (key,label) => <label className="pc-channel-check" key={key}><input type="checkbox" checked={!!value[key]} disabled={disabled} onChange={change(key,'checkbox')}/><span>{label}</span></label>;
  return <div className="pc-channel-fields">
    {!advancedOnly && <>{field(server?'listenAddress':'remoteAddress', server?'转发监听地址':'采集地址','text',{required:true})}
    {field('port',server?'转发端口':'采集端口','number',{required:true,min:1,max:65535})}
    {field('commonAddress','公共地址','number',{required:true,min:1,max:maximumCommonAddress})}</>}
    {!server && !basicOnly && <>{field('localAddress','本地绑定地址（可空）')}{field('stationTimeZone','站点时区（可空）','text',{placeholder:'Asia/Shanghai'})}{field('reconnectIntervalMs','重连间隔（毫秒）','number',{required:true,min:1,max:3600000})}{check('autoReconnect','自动重连')}{check('automaticGeneralInterrogation','连接后总召')}</>}
  </div>;
}

export function ChannelEditor({value, onChange, onSave, onCancel, busy = false, editing = false, showNode = true, maximumCommonAddress = 65535, server = false, canSave = true, saveLabel = '保存通道草稿', hint = '保存只修改草稿。通信参数变化可能导致重连，发布或应用后才影响运行。', protocolOptions, compact = false}) {
  const [error,setError] = useState('');
  const advanced = !!protocolOptions && value.protocol === 'iec61850';
  return <form className="pc-channel-editor" id="draft-channel-form" onSubmit={event=>{event.preventDefault();if(busy || !canSave)return;const failure=advanced ? '' : validateClient(value.settings,maximumCommonAddress,server);setError(failure);if(!failure)onSave(value);}}>
    <div className="pc-channel-heading"><h3>{editing?'编辑采集通道':'新建采集通道'}</h3><span className="pc-channel-badge">草稿</span></div>
    <div className="pc-channel-fields">
      {protocolOptions && <label htmlFor="draft-channel-protocol"><span>采集协议</span><select id="draft-channel-protocol" value={value.protocol || 'iec104'} disabled={busy || editing} onChange={event=>onChange({...value,protocol:event.target.value})}>{protocolOptions.map(option=><option key={option.value} value={option.value}>{option.label}</option>)}</select></label>}
      <label><span>通道 ID</span><input id="draft-channel-id" value={value.id} readOnly={editing} disabled={busy} required pattern="[A-Za-z0-9][A-Za-z0-9._:-]{0,63}" maxLength={64} onChange={event=>onChange({...value,id:event.target.value})}/></label>
      {showNode && <label><span>负责节点 ID</span><input id="draft-channel-node" value={value.nodeId || ''} readOnly={editing} disabled={busy} required pattern="[A-Za-z0-9][A-Za-z0-9._:-]{0,63}" maxLength={64} onChange={event=>onChange({...value,nodeId:event.target.value})}/></label>}
      <label className="pc-channel-check"><input id="draft-channel-enabled" type="checkbox" checked={value.enabled} disabled={busy} onChange={event=>onChange({...value,enabled:event.target.checked})}/><span>配置启用</span></label>
    </div>
    {advanced ? <p className="pc-channel-hint">IEC61850 MMS 连接、报告订阅和 SCL 资源在高级运行模型工件中配置。请使用此通道 ID 和负责节点，保存工件时由服务端核验。</p> : <>
      <Iec104Fields server={server} value={value.settings} onChange={settings=>onChange({...value,settings})} disabled={busy} maximumCommonAddress={maximumCommonAddress} basicOnly={compact}/>
      {compact && !server && <details className="pc-channel-advanced"><summary>高级连接参数</summary><Iec104Fields value={value.settings} onChange={settings=>onChange({...value,settings})} disabled={busy} maximumCommonAddress={maximumCommonAddress} advancedOnly/></details>}
    </>}
    <p className="pc-channel-hint">{hint}</p>
    {error && <p className="pc-channel-error" role="alert">{error}</p>}
    <div className="pc-channel-actions"><button className="pc-channel-button pc-primary" id="draft-channel-create" disabled={busy || !canSave} type="submit">{busy?'正在处理…':saveLabel}</button><button className="pc-channel-button" disabled={busy} type="button" onClick={onCancel}>取消</button></div>
  </form>;
}
