import React, {useEffect, useMemo, useRef, useState} from 'react';
import {EditorDialog} from './ComponentPanels.jsx';
import {SceneSvg} from './SceneSvg.jsx';
import {convertLegacy} from './legacy-import.mjs';
import {maxLegacyBytes} from './legacy-xml.mjs';
import './legacy-import.css';

function downloadReport(report) {
  const url = URL.createObjectURL(new Blob([JSON.stringify(report,null,2)],{type:'application/json'}));
  const link = document.createElement('a');
  link.href = url;
  link.download = 'legacy-conversion-report.json';
  link.click();
  setTimeout(() => URL.revokeObjectURL(url),1000);
}

function ConversionSummary({report}) {
  const groups = useMemo(() => {
    const rows = new Map();
    for (const {index,sourceId,tag,reason} of report.issues) {
      const key = JSON.stringify([tag,reason]);
      if (!rows.has(key)) rows.set(key,{key,tag,reason,index,sourceId,count:0});
      rows.get(key).count++;
    }
    return [...rows.values()].sort((a,b) => b.count-a.count);
  },[report]);
  return <aside className="sc-legacy-summary" aria-label="转换差异">
    <div className="sc-legacy-heading"><strong>待复核项</strong>
      <button type="button" onClick={() => downloadReport(report)}>导出转换报告</button></div>
    <div className="sc-legacy-counts">
      <span><b>{report.elements}</b>图元</span><span><b>{report.layers}</b>图层</span>
      <span><b>{report.wires}</b>折线</span><span><b>{report.anchors}</b>已接端点</span>
      <span><b>{report.geometry}</b>几何还原</span><span><b>{report.approximate}</b>近似项</span>
      <span><b>{report.placeholders}</b>占位项</span><span><b>{report.skipped}</b>跳过项</span>
    </div>
    {report.unattached > 0 && <div className="sc-legacy-note">有 {report.unattached} 个折线端点未关联。请区分装饰线和导线并核对接线。</div>}
    <div className="sc-legacy-diff">
      {groups.length === 0 && <p>未记录额外差异，请核对预览。</p>}
      {groups.slice(0,60).map(g => <div key={g.key}>
        <div><strong>{g.tag}</strong><small>{g.count} 项</small></div>
        <span>{g.reason}</span>
        <small>首项 · {g.sourceId ? 'ID '+g.sourceId : 'XML 节点 '+g.index}</small>
      </div>)}
      {groups.length > 60 && <p>仅列前 60 类，完整明细见转换报告。</p>}
    </div>
  </aside>;
}

export function LegacyImportDialog({scene,onClose,onApply}) {
  const [result,setResult] = useState(null), [error,setError] = useState(''), [busy,setBusy] = useState(false);
  const request = useRef(0);
  useEffect(() => () => {request.current++;},[]);
  async function read(event) {
    const file = event.target.files?.[0];
    if (!file) return;
    event.target.value = '';
    const id = ++request.current;
    setBusy(true);setError('');setResult(null);
    try {
      if (!file.size || file.size > maxLegacyBytes) throw new Error('请选择不超过 2 MiB 的非空旧图。');
      const bytes = await file.arrayBuffer();
      if (id !== request.current) return;
      setResult({...convertLegacy(bytes,scene),name:file.name,source:scene});
    } catch (reason) {
      if (id === request.current) setError(reason.message || '无法读取旧图。');
    } finally {if (id === request.current) setBusy(false);}
  }
  const ready = !busy && result?.source === scene;
  function apply() {
    if (!ready) return;
    try {onApply(result.scene);}
    catch (reason) {setError(reason.message || '无法应用到当前画面。');}
  }
  return <EditorDialog title="旧图转换" action="应用到编辑区" disabled={!ready} onSubmit={apply} onClose={onClose}
    description="应用后替换当前画面内容，保留画面 ID 和名称。可撤销，保存草稿前不会写入工程。">
    <div className="sc-legacy-import">
      <div className="sc-legacy-file">
        <label>选择旧图文件<input type="file" aria-label="选择旧图文件" accept=".g,.xml,.svg" onChange={read}/></label>
        <span>{busy ? '正在读取…' : result?.name || 'MCurveMeta V2.14 XML · G · SVG'}</span>
        <small>{result ? [result.report.format,result.report.encoding.toUpperCase(),
          result.scene.width+' × '+result.scene.height].join(' · ') : 'UTF-8 / GBK · 最大 2 MiB'}</small>
      </div>
      {error && <div role="alert" className="sc-error">{error}</div>}
      {result && result.source !== scene && <div role="alert" className="sc-error">画面已变化，请重新选择旧图。</div>}
      {ready && <>
        <div className="sc-legacy-body">
          <div className="sc-legacy-preview"><SceneSvg scene={result.scene} hideNavigation/></div>
          <ConversionSummary report={result.report}/>
        </div>
        <div className="sc-legacy-note">{result.report.review} 隐藏对象和外部资源不载入。</div>
      </>}
    </div>
  </EditorDialog>;
}
