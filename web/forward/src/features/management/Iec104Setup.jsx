import { useState } from "react";
import {Iec104Fields} from "@powercomm/channel-ui/v1";

const sample = () => "id,name,type,inputIoa,outputIoa\n" + Array.from({ length: 200 }, (_, index) => {
  const i = index + 1;
  return `p${i},辅控点${i},${i <= 100 ? 1 : 13},${i},${1000 + i}`;
}).join("\n");

export function Iec104Setup({ client, disabled, onPreview, onError }) {
  const [values, setValues] = useState({ remoteAddress: "127.0.0.1", remotePort: 2404, remoteCommonAddress: 1, listenAddress: "0.0.0.0", listenPort: 2405, localCommonAddress: 1 });
  const [csv, setCsv] = useState(sample);
  const [busy, setBusy] = useState(false);
  return <section className="panel management-section"><h2>IEC104 首版配置</h2><p>一个采集通道 → 一个转发通道。点表由服务解析，生成配置后仍需保存、校验并应用。已有未保存修改时请先处理，再生成配置。</p>
    <form onSubmit={async (event) => {
      event.preventDefault(); setBusy(true);
      try { const result = await client.iec104Preview({ ...values, pointsCsv: csv }); onPreview(result); }
      catch (error) { onError(error); } finally { setBusy(false); }
    }}>
      <h3>采集通道</h3>
      <Iec104Fields basicOnly prefix="preview-client" maximumCommonAddress={65534} disabled={disabled || busy} value={{remoteAddress:values.remoteAddress,port:values.remotePort,commonAddress:values.remoteCommonAddress}} onChange={value=>setValues({...values,remoteAddress:value.remoteAddress,remotePort:value.port,remoteCommonAddress:value.commonAddress})}/>
      <h3>转发通道</h3>
      <Iec104Fields server basicOnly prefix="preview-server" maximumCommonAddress={65534} disabled={disabled || busy} value={{listenAddress:values.listenAddress,port:values.listenPort,commonAddress:values.localCommonAddress}} onChange={value=>setValues({...values,listenAddress:value.listenAddress,listenPort:value.port,localCommonAddress:value.commonAddress})}/>
      <label className="management-import">载入 CSV 点表<input type="file" accept=".csv,text/csv" disabled={disabled || busy} onChange={async (event) => {
        const file = event.target.files?.[0]; if (!file) return;
        try { if (file.size > 1048576) throw new Error("点表不能超过 1 MiB"); setCsv(await file.text()); }
        catch (error) { onError(error); } event.target.value = "";
      }} /></label>
      <p>表头：id,name,type,inputIoa,outputIoa。类型 1 为单点遥信，13 为短浮点遥测；支持 CSV 引号。默认提供 200 点示例，可修改后使用。</p>
      <label className="setting-field"><span>CSV 点表内容</span><textarea className="management-editor management-csv" rows={8} value={csv} disabled={disabled || busy} onChange={(event) => setCsv(event.target.value)} /></label>
      <button className="primary-button" type="submit" disabled={disabled || busy}>{busy ? "服务端解析中…" : "生成待保存配置"}</button>
    </form>
  </section>;
}
