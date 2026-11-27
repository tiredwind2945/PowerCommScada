import React, {useEffect, useRef, useState} from 'react';

const typeLabel={single_point:'单点遥信',double_point:'双点位置',integer:'整数遥测',analog:'浮点遥测'};

export function MmsAcquisitionEditor({client,revisionId,source,original,disabled,onChange,onBusy,children}) {
  const [devices,setDevices]=useState([]),[catalog,setCatalog]=useState(null);
  const [report,setReport]=useState(''),[page,setPage]=useState(0),[busy,setBusy]=useState(false),[error,setError]=useState('');
  const [deviceOffset,setDeviceOffset]=useState(0),[deviceCount,setDeviceCount]=useState(0);
  const generation=useRef(0), busyCallback=useRef(onBusy);busyCallback.current=onBusy;
  const uploadedModel=useRef(null);
  const selection=source.mms || {ied:'',accessPoint:'',reports:[],points:[]};
  async function run(action) {
    const ticket=++generation.current;
    const current=()=>ticket===generation.current;
    setError('');setBusy(true);busyCallback.current?.(true);
    try {await action(current);}catch(e){if(current())setError(e.message);}
    finally{if(current()){setBusy(false);busyCallback.current?.(false);}}
  }
  useEffect(()=>()=>{++generation.current;busyCallback.current?.(false);},[]);
  async function directory(resource,offset,current) {
    const r=await client.sclCatalog(resource,{revisionId,offset});
    if(current()){setDevices(r.devices);setDeviceCount(r.total);setDeviceOffset(offset);}
    return r;
  }
  async function loadPoints(resource,m,filter,offset,current) {
    const r=await client.sclCatalog(resource,{revisionId,ied:m.ied,accessPoint:m.accessPoint,report:filter,offset});
    if(current()){setCatalog(r);setPage(offset);setReport(filter);}
  }
  useEffect(()=>{
    if(!original)return;
    void run(async current=>{
      const directoryPage=await directory(original,0,current);
      if (!current()) return;
      let device=selection;
      if (uploadedModel.current===original.sha256 && !selection.ied && directoryPage.total===1 && directoryPage.devices.length===1) {
        device={...selection,...directoryPage.devices[0]};
        onChange(original,device);
      }
      uploadedModel.current=null;
      if (device.ied) await loadPoints(original,device,'',0,current);
    });
  },[original?.sha256,original?.uploadId,revisionId]);
  function upload(file) {
    if(!file)return;
    void run(async current=>{
      const resource=await client.uploadScl(file);
      if(!current())return;
      uploadedModel.current=resource.sha256;
      if(resource.sha256!==original?.sha256){
        setCatalog(null);setReport('');setDevices([]);setDeviceCount(0);setDeviceOffset(0);
      }
      onChange(resource,resource.sha256===original?.sha256?selection:{ied:'',accessPoint:'',reports:[],points:[]});
    });
  }
  function selectDevice(value) {
    if(!value)return;
    const [ied,accessPoint]=JSON.parse(value);
    const next={ied,accessPoint,reports:[],points:[]};
    void run(async current=>{await loadPoints(original,next,'',0,current);if(current())onChange(original,next);});
  }
  function changeSubscription(checked) {
    if(checked){onChange(original,{...selection,reports:[...selection.reports,report]});return;}
    const reports=selection.reports.filter(key=>key!==report);
    const reportInstances={...selection.reportInstances};delete reportInstances[report];
    if(!reports.length){onChange(original,{...selection,reports,reportInstances,points:[]});return;}
    void run(async current=>{
      const retained=new Set(selection.points);
      let offset=0;
      while(current()){
        const result=await client.sclCatalog(original,{revisionId,ied:selection.ied,accessPoint:selection.accessPoint,report,offset});
        for(const point of result.points)if(!point.reports.some(id=>reports.includes(id)))retained.delete(point.key);
        offset+=result.points.length;
        if(offset>=result.total||!result.points.length)break;
      }
      if(current())onChange(original,{...selection,reports,reportInstances,points:[...retained]});
    });
  }
  const locked=disabled||busy;
  const deviceValue=selection.ied?JSON.stringify([selection.ied,selection.accessPoint]):'';
  const uniqueDeviceSelected=deviceCount===1 && devices[0]?.ied===selection.ied && devices[0]?.accessPoint===selection.accessPoint;
  const selectedReport = catalog?.reports.find(r => r.key === report);
  const selectedOnPage=(catalog?.points||[]).filter(p=>p.reports.some(r=>selection.reports.includes(r)));
  function togglePoint(key) {
    const points=selection.points.includes(key)?selection.points.filter(p=>p!==key):[...selection.points,key];
    onChange(original,{...selection,points});
  }
  function instanceField(r) {
    return <label key={r.key}>分配给本客户端的报告实例{r.instances===1 && <small>{r.key}</small>}
      <select value={selection.reportInstances?.[r.key]||''} disabled={locked} onChange={e=>{
        const reportInstances={...selection.reportInstances};
        if(e.target.value)reportInstances[r.key]=Number(e.target.value);else delete reportInstances[r.key];
        onChange(original,{...selection,reportInstances});
      }}><option value="">{r.instances>1?'请选择现场分配的实例号':'使用模型原名'}</option>
      {Array.from({length:Math.min(99,r.instances)},(_,i)=><option value={i+1} key={i}>{String(i+1).padStart(2,'0')}</option>)}</select></label>;
  }
  return <><section className="ps-scl-editor" aria-label="MMS 采集模型">
    <div className="ps-file-field quick-setup-row-content">
      <span className="ps-file-label">装置模型</span>
      <span className="ps-central-file-prompt">{original?.name || '请选择 SCD、CID 或 ICD 文件'}</span>
      <label className="ps-file-action">{original?'替换模型':'选择文件'}<input aria-label="装置模型" type="file" accept=".scd,.cid,.icd,.scl" disabled={locked} onChange={e=>{upload(e.target.files[0]);e.target.value='';}}/></label>
    </div>
    {uniqueDeviceSelected && <span>IED / 接入点 · {selection.ied} / {selection.accessPoint}</span>}
    {!!devices.length && !uniqueDeviceSelected && <><label>IED / 接入点<select value={deviceValue} disabled={locked} onChange={e=>selectDevice(e.target.value)}>
      <option value="">请选择装置</option>
      {deviceValue&&!devices.some(d=>d.ied===selection.ied&&d.accessPoint===selection.accessPoint)&&<option value={deviceValue}>{selection.ied} / {selection.accessPoint}</option>}
      {devices.map(d=><option key={JSON.stringify(d)} value={JSON.stringify([d.ied,d.accessPoint])}>{d.ied} / {d.accessPoint}</option>)}
    </select></label>{deviceCount>100&&<div className="ps-channel-row-actions">
      <button type="button" disabled={locked||!deviceOffset} onClick={()=>run(c=>directory(original,deviceOffset-100,c))}>上一页装置</button>
      <button type="button" disabled={locked||deviceOffset+100>=deviceCount} onClick={()=>run(c=>directory(original,deviceOffset+100,c))}>下一页装置</button></div>}</>}
    {catalog&&<><label>报告控制块<select disabled={locked} value={report} onChange={e=>{const key=e.target.value;void run(c=>loadPoints(original,selection,key,0,c));}}>
      <option value="">全部测点（含无报告覆盖）</option>{catalog.reports.map(r=><option key={r.key} value={r.key}>{r.key} · {r.buffered?'缓冲':'非缓冲'} · {r.dataset}</option>)}
    </select></label>{report&&<label className="ps-scl-subscribe"><input type="checkbox" disabled={locked || (selectedReport?.subscribable === false && !selection.reports.includes(report))} checked={selection.reports.includes(report)} onChange={e=>changeSubscription(e.target.checked)}/>订阅此报告</label>}
    {selectedReport?.subscribable === false && <p>此报告缺少有效的 RptID、数据集或配置版本，无法订阅。</p>}
    {selection.reports.includes(report) && selectedReport?.indexed && selectedReport.instances>1 && instanceField(selectedReport)}
    <p>已选 {selection.reports.length} 个报告 · {selection.points.length} 个点</p>
    <button type="button" disabled={locked||!selectedOnPage.length} onClick={()=>onChange(original,{...selection,points:[...new Set([...selection.points,...selectedOnPage.map(p=>p.key)])]})}>选择本页有报告覆盖的点</button>
    <div className="ps-scl-points">{catalog.points.map(p=><label key={p.key}><input type="checkbox" disabled={locked||!p.reports.some(r=>selection.reports.includes(r))} checked={selection.points.includes(p.key)} onChange={()=>togglePoint(p.key)}/><span>{p.name||p.reference}<small>{p.key}</small></span><small>{typeLabel[p.type]}{!p.reports.length?' · 无报告覆盖':''}</small></label>)}</div>
    {catalog.total>100 && <div className="ps-channel-row-actions"><button type="button" disabled={locked||!page} onClick={()=>run(c=>loadPoints(original,selection,report,page-100,c))}>上一页测点</button>
    <span>{Math.min(page+1,catalog.total)}–{page+catalog.points.length} / {catalog.total}</span><button type="button" disabled={locked||page+100>=catalog.total} onClick={()=>run(c=>loadPoints(original,selection,report,page+100,c))}>下一页测点</button></div>}</>}
    {busy&&<p role="status">正在读取 SCL 模型…</p>}{error&&<p role="alert" className="eg-inline-alert">{error}</p>}
  </section>
    <details className="ps-central-advanced">
      <summary>高级设置</summary>
      <div className="ps-central-advanced-content">{children}
        {catalog?.reports.filter(r=>r.indexed && r.instances===1 && selection.reports.includes(r.key)).map(instanceField)}
      </div>
    </details></>;
}
