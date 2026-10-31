import {useState} from 'react';
import {subscriptionDefaults, catalogPointSuggestions} from './iec61850Draft.mjs';

const display = value => value == null ? '' : String(value);
const number = value => value === '' ? '' : Number(value);

function Field({label, value, disabled, onChange, numeric, min = 1, max = 2147483647, required = false, readOnly = false}) {
  return <label className="setting-field"><span>{label}</span><input value={display(value)} disabled={disabled} readOnly={readOnly} required={required}
    {...(numeric ? {type: 'number', min, max, step: 1} : {})} onChange={event => onChange(numeric ? number(event.target.value) : event.target.value)}/></label>;
}
function Check({label, value, disabled, onChange}) {
  return <label className="pc-channel-check"><input type="checkbox" checked={value === true} disabled={disabled} onChange={event => onChange(event.target.checked)}/><span>{label}</span></label>;
}
function ListPager({count, offset, onChange, label}) {
  return <div className="management-pager"><span>{label} {count} 条 · 当前 {count ? offset + 1 : 0}～{Math.min(offset + 25, count)}</span>
    <button type="button" className="ghost-button" disabled={!offset} onClick={() => onChange(Math.max(0, offset - 25))}>上一页</button>
    <button type="button" className="ghost-button" disabled={offset + 25 >= count} onClick={() => onChange(offset + 25)}>下一页</button></div>;
}

export function Iec61850Fields({value, onChange, disabled, resources = [], catalog, originalConfig}) {
  const [offset, setOffset] = useState(0);
  const [networkOffset, setNetworkOffset] = useState(0);
  const server = value.type === 'iec61850-server';
  const patch = values => onChange({...value, ...values});
  const subscriptions = Array.isArray(value.subscriptions) ? value.subscriptions : [];
  const networks = Array.isArray(value.networkBindings) ? value.networkBindings : [];
  const ieds = Array.isArray(value.iedFilter) ? value.iedFilter : [];
  const start = offset < (server ? ieds.length : subscriptions.length) ? offset : 0;
  const networkStart = networkOffset < networks.length ? networkOffset : 0;
  const patchItem = (key, index, values) => patch({[key]: value[key].map((item, itemIndex) => itemIndex === index ? {...item, ...values} : item)});
  const field = (key, label, options = {}) => <Field key={key} label={label} value={value[key]} disabled={disabled} onChange={item => patch({[key]: item})} {...options}/>;
  const reports = (catalog?.reports ?? []).filter(item => item.ied === value.expectedIed && item.accessPoint === value.defaultAccessPoint).slice(0, 20);

  return <div className="management-iec61850-fields">
    <h4>IEC61850 MMS {server ? 'Server' : 'Client'}</h4>
    <p>原件与引用须通过服务器完整预检。当前表单仅提供 MMS 数据读写与报告订阅，不提供控制、GOOSE 或 SV。</p>
    <div className="pc-channel-fields">
      <label className="setting-field"><span>SCL 资源 ID</span><input list="iec61850-resource-options" value={display(value.scdResourceId)} disabled={disabled} required onChange={event => patch({scdResourceId: event.target.value})}/>
        <datalist id="iec61850-resource-options">{resources.filter(item => typeof item?.id === 'string').map((item, index) => <option key={`${item.id}-${index}`} value={item.id}>{display(item.fileName)}</option>)}</datalist><small>先在 SCL 资源面板解析原件并写入工程；资源随配置修订保存。</small></label>
      {field(server ? 'listenAddress' : 'remoteAddress', server ? 'MMS 监听 IP 地址' : 'MMS 远端 IP 地址', {required: true})}
      {field('port', 'MMS 端口', {numeric: true, max: 65535, required: true})}
      {!server && <>{field('localAddress', 'MMS 本地 IP 地址 · 可空')}{field('expectedIed', '预期 IED', {required: true})}{field('defaultAccessPoint', '默认 AccessPoint', {required: true})}
        {['associationTimeoutMs', 'requestTimeoutMs', 'reconnectIntervalMs'].map((key, index) => field(key, ['关联超时 · 毫秒', 'MMS 请求超时 · 毫秒', 'MMS 重连间隔 · 毫秒'][index], {numeric: true, required: true}))}
        <Check label="MMS 自动重连" value={value.autoReconnect} disabled={disabled} onChange={autoReconnect => patch({autoReconnect})}/></>}
      {server && <>{field('maximumConnections', 'MMS 最大连接数', {numeric: true, required: true})}{field('requiredCapabilities', '服务能力 · BasicMms = 1', {numeric: true, max: 63, required: true, readOnly: true})}
        <p>当前服务仅提供 BasicMms，表单不会开启 TLS 或其他高级能力。{value.requiredCapabilities !== 1 && '已有能力掩码完整保留；请使用高级 JSON 核对，运行能力以服务器预检为准。'}</p></>}
    </div>
    {catalog && <p>所选原件包含 {(catalog.ieds ?? []).map(item => display(item.name)).slice(0, 10).join('、') || '无 IED'}。{catalog.truncated && '目录已截断；未展示引用可手填，完整预检仍以服务器为准。'}</p>}
    {!server ? <>
      <h4>报告订阅（{subscriptions.length} 条）</h4><p>没有报告订阅时不会自动产生报告采集；可使用运行通道的单值读取。报告的品质和源时标来自配置的 q/t 引用。</p>
      {!Array.isArray(value.subscriptions) && <p role="alert">subscriptions 不是数组，请先修正高级 JSON。</p>}
      <button type="button" className="ghost-button" disabled={disabled || !Array.isArray(value.subscriptions)} onClick={() => {patch({subscriptions: [...subscriptions, subscriptionDefaults()]}); setOffset(Math.floor(subscriptions.length / 25) * 25);}}>新增 MMS 报告订阅</button>
      {subscriptions.slice(start, start + 25).map((item, localIndex) => {
        const index = start + localIndex;
        if (!item || typeof item !== 'object' || Array.isArray(item)) return <p role="alert" key={index}>报告第 {index + 1} 项不是对象，请修正高级 JSON。</p>;
        const change = values => patchItem('subscriptions', index, values);
        const original = (Array.isArray(originalConfig?.subscriptions) ? originalConfig.subscriptions : []).some(previous => previous?.id === item.id && item.id);
        return <details key={index} open><summary>报告 {index + 1} · {display(item.id) || '待填写 ID'}</summary><div className="pc-channel-fields">
          <Field label="报告订阅稳定 ID" value={item.id} required readOnly={original} disabled={disabled} onChange={id => change({id})}/>
          <Field label="报告 domain" value={item.domain} required disabled={disabled} onChange={domain => change({domain})}/>
          <Field label="报告控制块引用 RCB" value={item.reportControlReference} required disabled={disabled} onChange={reportControlReference => change({reportControlReference})}/>
          <label className="setting-field"><span>从服务目录选择报告 · 最多 20 项</span><select value="" disabled={disabled || !reports.length} onChange={event => {const report = reports[Number(event.target.value)]; if (report) change({domain: report.domain, reportControlReference: report.reportControlReference});}}><option value="">选择后填入 domain 与 RCB</option>{reports.map((report, reportIndex) => <option key={reportIndex} value={reportIndex}>{display(report.domain)} / {display(report.reportControlReference)} · {report.buffered ? 'BRCB' : 'URCB'}</option>)}</select></label>
          <label className="setting-field"><span>报告保留方式</span><select value={display(item.reservation)} disabled={disabled} onChange={event => change({reservation: Number(event.target.value)})}>{['不保留', '保留', '按时限保留'].map((label, id) => <option key={id} value={id}>{label}</option>)}</select></label>
          {[['reservationSeconds', '报告保留秒数', 0, 65535], ['maximumSegments', '报告最大分段', 1, 32], ['maximumBytes', '报告最大字节数', 1, 1048576], ['assemblyTimeoutMs', '报告组装超时 · 毫秒', 1, 2147483647]].map(([key, label, min, max]) => <Field key={key} label={label} value={item[key]} numeric min={min} max={max} required disabled={disabled} onChange={result => change({[key]: result})}/>)}
          {[['required', '报告订阅为必需'], ['enableOnStart', '启动时启用报告'], ['generalInterrogationOnStart', '启动时报告总召 GI']].map(([key, label]) => <Check key={key} label={label} value={item[key]} disabled={disabled} onChange={result => change({[key]: result})}/>)}
        </div><button type="button" className="text-button" disabled={disabled} onClick={() => patch({subscriptions: subscriptions.filter((_, itemIndex) => itemIndex !== index)})}>移除此报告订阅 · 尚未写入工程</button></details>;
      })}<ListPager count={subscriptions.length} offset={start} onChange={setOffset} label="报告订阅"/>
    </> : <>
      <h4>服务 IED 列表</h4><button type="button" className="ghost-button" disabled={disabled || !Array.isArray(value.iedFilter)} onClick={() => {patch({iedFilter: [...ieds, '']}); setOffset(Math.floor(ieds.length / 25) * 25);}}>新增服务 IED</button>
      {ieds.slice(start, start + 25).map((item, localIndex) => <div className="management-filters" key={start + localIndex}><Field label="服务 IED 名称" value={item} required disabled={disabled} onChange={name => patch({iedFilter: ieds.map((old, index) => index === start + localIndex ? name : old)})}/><button type="button" className="text-button" disabled={disabled} onClick={() => patch({iedFilter: ieds.filter((_, index) => index !== start + localIndex)})}>移除此 IED</button></div>)}
      <ListPager count={ieds.length} offset={start} onChange={setOffset} label="服务 IED"/>
      <h4>服务网络绑定（{networks.length} 条）</h4><p>按 SCL Communication 匹配服务地址与 IED / AccessPoint；未配置列表时由服务器模型预检处理。</p>
      <button type="button" className="ghost-button" disabled={disabled || !Array.isArray(value.networkBindings)} onClick={() => {patch({networkBindings: [...networks, {serviceAddress: '', ied: '', networkLeg: '', accessPoint: ''}]}); setNetworkOffset(Math.floor(networks.length / 25) * 25);}}>新增 MMS 服务网络绑定</button>
      {networks.slice(networkStart, networkStart + 25).map((item, localIndex) => {
        const index = networkStart + localIndex;
        if (!item || typeof item !== 'object' || Array.isArray(item)) return <p key={index} role="alert">网络绑定第 {index + 1} 项不是对象，请修正高级 JSON。</p>;
        return <details key={index} open><summary>网络绑定 {index + 1} · {display(item.ied)}</summary><div className="pc-channel-fields">{[['serviceAddress', '服务绑定 IP 地址'], ['ied', '网络绑定 IED'], ['accessPoint', '网络绑定 AccessPoint'], ['networkLeg', '网络段 networkLeg · 可空']].map(([key, label]) => <Field key={key} label={label} value={item[key]} required={key !== 'networkLeg'} disabled={disabled} onChange={result => patchItem('networkBindings', index, {[key]: result})}/>)}</div><button type="button" className="text-button" disabled={disabled} onClick={() => patch({networkBindings: networks.filter((_, itemIndex) => itemIndex !== index)})}>移除此网络绑定 · 尚未写入工程</button></details>;
      })}<ListPager count={networks.length} offset={networkStart} onChange={setNetworkOffset} label="网络绑定"/>
    </>}
  </div>;
}

export function Iec61850BindingFields({directionReadOnly = false, record, onChange, disabled, editing, pointField, channelField, catalog, channel}) {
  const [query, setQuery] = useState('');
  const address = record.address;
  const patch = values => onChange({...record, ...values});
  const patchAddress = values => patch({address: {...address, ...values}});
  const suggestions = catalogPointSuggestions(catalog, query, {ied: address.ied || channel?.config?.expectedIed, accessPoint: address.accessPoint || channel?.config?.defaultAccessPoint});
  return <>
    <Field label="绑定稳定 ID" value={record.id} required readOnly={editing} disabled={disabled} onChange={id => patch({id})}/>{pointField}{channelField}
    <label className="setting-field"><span>MMS 绑定方向</span><select value={record.mode} disabled={disabled || directionReadOnly} onChange={event => {const mode = Number(event.target.value); patch({mode, channelId: '', address: {...address, access: mode}});}}><option value="0">输入 · Observe</option><option value="1">输出 · Publish</option></select></label>
    <Check label="绑定配置启用" value={record.enabled} disabled={disabled} onChange={enabled => patch({enabled})}/>
    {[['ied', '绑定 IED'], ['accessPoint', '绑定 AccessPoint'], ['domain', '绑定 MMS domain'], ['valueReference', 'MMS 值引用'], ['qualityReference', 'MMS 品质引用 · 可空'], ['timestampReference', 'MMS 时标引用 · 可空']].map(([key, label]) => <Field key={key} label={label} value={address[key]} required={['domain', 'valueReference'].includes(key) || (record.mode === 1 && ['ied', 'accessPoint'].includes(key))} disabled={disabled} onChange={result => patchAddress({[key]: result})}/>)}
    <p>输入的 IED / AccessPoint 留空时使用 Client 默认值；输出须显式填写。访问语义固定为{record.mode === 0 ? ' Observe' : ' Publish'}，不用于遥控。品质和时标引用须指向 Quality / Timestamp 字段。</p>
    <Field label="搜索所选 SCL 的 MMS 点引用" value={query} disabled={disabled} onChange={setQuery}/>
    <label className="setting-field"><span>从服务目录填入绑定 · 最多 20 项</span><select value="" disabled={disabled || !suggestions.items.length} onChange={event => {const item = suggestions.items[Number(event.target.value)]; if (item) patchAddress({ied: item.ied, accessPoint: item.accessPoint, domain: item.domain, valueReference: item.valueReference, qualityReference: item.qualityReference ?? '', timestampReference: item.timestampReference ?? ''});}}><option value="">选择值引用</option>{suggestions.items.map((item, index) => <option key={index} value={index}>{item.domain}/{item.valueReference} · {['Boolean', 'Integer', 'Real'][item.valueType] ?? '未知类型'}</option>)}</select><small>当前匹配 {suggestions.total} 项。{catalog?.truncated ? '服务目录已截断；其他引用可手填。' : ''}类型与完整资源引用由服务器校验。</small></label>
  </>;
}
