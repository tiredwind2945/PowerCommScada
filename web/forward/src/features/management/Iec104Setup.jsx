import {useState} from "react";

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
    <div className="forward-quick-intro"><p>导入点表，填写设备和巡视主机地址，即可生成配置。</p><span className="forward-quick-protocol">IEC 104 → UDP</span></div>
    <form onInvalid={event => {const details = event.target.closest("details"); if (details) details.open = true;}} onSubmit={async event => {
      event.preventDefault();
      if (!csv.trim()) {setFileError('请先选择点表或填写 CSV 内容。'); return;}
      setFileError(''); setBusy(true);
      try {const result = await client.iec104Preview({...values, udpForward: true, pointsCsv: csv}); if (onPreview(result) !== false) {setConfirmed(false); onPendingChange?.(false);}}
      catch (error) {onError(error);} finally {setBusy(false);}
    }}>
      <div className="forward-quick-fields">
        <label className="setting-field"><span>采集装置 IP</span><input required maxLength={128} placeholder="例如 192.168.1.10" value={values.remoteAddress} disabled={locked} onChange={event => editValues({...values, remoteAddress: event.target.value})}/></label>
        <label className="setting-field"><span>巡视主机 IP</span><input required maxLength={128} placeholder="例如 192.168.1.20" value={values.udpRemoteAddress} disabled={locked} onChange={event => editValues({...values, udpRemoteAddress: event.target.value})}/></label>
        <label className="setting-field"><span>巡视站号</span><input type="number" min="0" max="65535" required value={values.stationId} disabled={locked} onChange={numberChange('stationId')}/></label>
      </div>
      <div className="forward-quick-upload">
        <div><strong>点表文件</strong><p>{fileName ? `已选择：${fileName}` : csv ? '已填写 CSV 内容' : '选择包含采集地址和监控索引的 CSV 文件'}</p></div>
        <label className={`forward-quick-file${locked ? ' is-disabled' : ''}`}>选择 CSV 文件<input type="file" accept=".csv,text/csv" disabled={locked} onChange={async event => {
          const file = event.target.files?.[0]; if (!file) return;
          onPendingChange?.(true); setBusy(true);
          try {if (file.size > 1048576) throw new Error("点表不能超过 1 MiB"); const content = await file.text(); editCsv(content); setFileName(file.name);}
          catch (error) {onError(error);} finally {setBusy(false); event.target.value = "";}
        }}/></label>
      </div>
      {fileError && <p className="forward-quick-error" role="alert">{fileError}</p>}
      <details className="forward-quick-details"><summary>高级设置与点表说明</summary>
        <div className="forward-quick-advanced">
          <div className="forward-quick-fields">
            <label className="setting-field"><span>采集端口</span><input type="number" min="1" max="65535" required value={values.remotePort} disabled={locked} onChange={numberChange('remotePort')}/></label>
            <label className="setting-field"><span>公共地址</span><input type="number" min="1" max="65534" required value={values.remoteCommonAddress} disabled={locked} onChange={numberChange('remoteCommonAddress')}/></label>
            <label className="setting-field"><span>UDP 接收端口</span><input type="number" min="1" max="65535" required value={values.udpRemotePort} disabled={locked} onChange={numberChange('udpRemotePort')}/></label>
          </div>
          <p>CSV 表头：id,name,type,inputIoa,monitorIndex。类型 1 为单点遥信，13 为短浮点遥测；监控索引须与巡视主机一致，不能直接假定等于采集地址。支持 CSV 引号，最多 2000 点、1 MiB。</p>
          <label className="setting-field"><span>CSV 点表内容</span><textarea className="management-editor management-csv" rows={8} value={csv} disabled={locked} onChange={event => {editCsv(event.target.value); setFileName('');}}/></label>
          <p>采用 EV8000 参考点值报文，UDP 不含完整质量信息；异常质量或无法表达的值不会发送。模拟量按六位小数舍入，缺少源时标时使用发送时间（Asia/Shanghai）；接收端兼容性须实际核对。</p>
        </div>
      </details>
      <label className="forward-quick-confirm"><input type="checkbox" required checked={confirmed} disabled={locked} onChange={event => setConfirmed(event.target.checked)}/><span>我已核对巡视站号和点表中的监控索引，并确认替换当前工程编辑区</span></label>
      <div className="forward-quick-actions"><button className="primary-button" type="submit" disabled={locked || !confirmed}>{busy ? "服务端解析中…" : "生成配置"}</button><button className="ghost-button" type="button" disabled={busy} onClick={clear}>清空</button><small>生成后还需保存、校验并应用，才会生效。</small></div>
    </form>
  </section>;
}
