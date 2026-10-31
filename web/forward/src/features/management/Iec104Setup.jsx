import {useState} from "react";
import {ArrowRight, DesktopTower, FileText, HardDrives} from "@phosphor-icons/react";

const initialValues = () => ({remoteAddress: "", remotePort: 2404, remoteCommonAddress: 1, udpRemoteAddress: "", udpRemotePort: 9300, stationId: 0});

export function Iec104Setup({client, disabled, onPreview, onError, onPendingChange}) {
  const [values, setValues] = useState(initialValues);
  const [csv, setCsv] = useState('');
  const [fileName, setFileName] = useState('');
  const [fileError, setFileError] = useState('');
  const [busy, setBusy] = useState(false);
  const [confirmed, setConfirmed] = useState(false);
  const editValues = value => {setValues(value); setConfirmed(false); onPendingChange?.(true);};
  const editCsv = value => {setCsv(value); setFileError(''); setConfirmed(false); onPendingChange?.(true);};
  const clear = () => {setValues(initialValues()); setCsv(''); setFileName(''); setFileError(''); setConfirmed(false); onPendingChange?.(false); onError(null);};
  const locked = disabled || busy;
  const numberChange = key => event => editValues({...values, [key]: event.target.value === '' ? '' : Number(event.target.value)});
  return <section className="forward-quick-setup" aria-label="采集转发快捷配置">
    <div className="forward-quick-flow" aria-label="采集装置、点表、接收端装置">
      <div><span className="forward-quick-icon"><DesktopTower size={25}/></span><p><strong>采集装置</strong><small>获取现场数据</small></p></div><ArrowRight className="forward-quick-arrow" size={24} aria-hidden="true"/>
      <div><span className="forward-quick-icon"><FileText size={25}/></span><p><strong>点表</strong><small>配置采集点位</small></p></div><ArrowRight className="forward-quick-arrow" size={24} aria-hidden="true"/>
      <div><span className="forward-quick-icon"><HardDrives size={25}/></span><p><strong>接收端装置</strong><small>转发采集数据</small></p></div>
    </div>
    <form onInvalid={event => {const details = event.target.closest("details"); if (details) details.open = true;}} onSubmit={async event => {
      event.preventDefault();
      if (!csv.trim()) {setFileError('请先选择点表或填写 CSV 内容。'); return;}
      setFileError(''); setBusy(true);
      try {const result = await client.iec104Preview({...values, udpForward: true, pointsCsv: csv}); if (onPreview(result) !== false) {setConfirmed(false); onPendingChange?.(false);}}
      catch (error) {onError(error);} finally {setBusy(false);}
    }}>
      <section className="forward-quick-row">
        <div className="forward-quick-row-title"><span className="forward-quick-icon"><DesktopTower size={26}/></span><div><h3>采集装置</h3><p>填写采集装置地址，用于获取现场数据。</p></div></div>
        <div className="forward-quick-row-fields"><label className="setting-field"><span>采集装置 IP 地址</span><input required maxLength={128} placeholder="例如 192.168.1.10" value={values.remoteAddress} disabled={locked} onChange={event => editValues({...values, remoteAddress: event.target.value})}/></label></div>
      </section>
      <section className="forward-quick-row">
        <div className="forward-quick-row-title"><span className="forward-quick-icon"><HardDrives size={26}/></span><div><h3>接收端装置</h3><p>填写接收端信息，将采集数据发送至目标装置。</p></div></div>
        <div className="forward-quick-row-fields forward-quick-row-fields-pair"><label className="setting-field"><span>接收端 IP 地址</span><input required maxLength={128} placeholder="例如 192.168.1.20" value={values.udpRemoteAddress} disabled={locked} onChange={event => editValues({...values, udpRemoteAddress: event.target.value})}/></label><label className="setting-field"><span>报文站号</span><input type="number" min="0" max="65535" required value={values.stationId} disabled={locked} onChange={numberChange('stationId')}/><small>须与接收端约定一致</small></label></div>
      </section>
      <section className="forward-quick-row">
        <div className="forward-quick-row-title"><span className="forward-quick-icon forward-quick-file-icon"><FileText size={26}/></span><div><h3>点表文件</h3><p>选择包含采集地址和监控索引的 CSV 点表。</p></div></div>
        <div className="forward-quick-row-fields"><div className="forward-quick-upload"><div><strong>CSV 点表</strong><p>{fileName ? `已选择：${fileName}` : csv ? '已填写 CSV 内容' : '尚未选择文件'}</p></div><label className={`forward-quick-file${locked ? ' is-disabled' : ''}`}>选择文件<input type="file" accept=".csv,text/csv" disabled={locked} onChange={async event => {
          const file = event.target.files?.[0]; if (!file) return;
          onPendingChange?.(true); setBusy(true);
          try {if (file.size > 1048576) throw new Error("点表不能超过 1 MiB"); const content = await file.text(); editCsv(content); setFileName(file.name);}
          catch (error) {onError(error);} finally {setBusy(false); event.target.value = "";}
        }}/></label></div>{fileError && <p className="forward-quick-error" role="alert">{fileError}</p>}</div>
      </section>
      <details className="forward-quick-details"><summary>高级通信参数与点表说明</summary>
        <div className="forward-quick-advanced">
          <div className="forward-quick-advanced-fields">
            <label className="setting-field"><span>采集端口</span><input type="number" min="1" max="65535" required value={values.remotePort} disabled={locked} onChange={numberChange('remotePort')}/></label>
            <label className="setting-field"><span>公共地址</span><input type="number" min="1" max="65534" required value={values.remoteCommonAddress} disabled={locked} onChange={numberChange('remoteCommonAddress')}/></label>
            <label className="setting-field"><span>UDP 接收端口</span><input type="number" min="1" max="65535" required value={values.udpRemotePort} disabled={locked} onChange={numberChange('udpRemotePort')}/></label>
          </div>
          <p>CSV 表头：id,name,type,inputIoa,monitorIndex。类型 1 为单点遥信，13 为短浮点遥测；监控索引须与接收端约定一致，不能直接假定等于采集地址。支持 CSV 引号，最多 2000 点、1 MiB。</p>
          <label className="setting-field"><span>CSV 点表内容</span><textarea className="management-editor management-csv" rows={8} value={csv} disabled={locked} onChange={event => {editCsv(event.target.value); setFileName('');}}/></label>
          <p>采用 EV8000 参考点值报文，UDP 不含完整质量信息；异常质量或无法表达的值不会发送。模拟量按六位小数舍入，缺少源时标时使用发送时间（Asia/Shanghai）；接收端兼容性须实际核对。</p>
        </div>
      </details>
      <label className="forward-quick-confirm"><input type="checkbox" required checked={confirmed} disabled={locked} onChange={event => setConfirmed(event.target.checked)}/><span>我已核对报文站号和点表中的监控索引，并确认替换当前工程编辑区</span></label>
      <div className="forward-quick-actions"><small>生成后还需保存、校验并应用，才会生效。</small><button className="ghost-button" type="button" disabled={busy} onClick={clear}>清空</button><button className="primary-button" type="submit" disabled={locked || !confirmed}>{busy ? "服务端解析中…" : "生成配置"}</button></div>
    </form>
  </section>;
}
