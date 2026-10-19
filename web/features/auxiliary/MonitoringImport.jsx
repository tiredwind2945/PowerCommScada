import React,{useEffect,useRef,useState} from 'react';
import {applyMonitoringImport,createMonitoringImport,monitoringImportMaximumBytes,previewMonitoringImport} from './monitoring-import.mjs';
import {monitoringProfile} from './monitoring.mjs';
function view(device){
  const monitoring=device.auxiliaryMonitoring;
  return {configurationStatus:device.configurationStatus,auxiliaryMonitoring:monitoring?{...monitoring,signals:monitoring.signals.map(signal=>({...signal,pointId:device.pointBindings.find(b=>b.slotId===signal.slotId)?.pointId||'',unit:device.slots.find(s=>s.slotId===signal.slotId)?.unit||''}))}:null};
}
export function MonitoringImport({directory,evidence,editable,scopeKey,onApply,onCheck}){
  const [text,setText]=useState(''),[plan,setPlan]=useState(null),[message,setMessage]=useState(''),[reading,setReading]=useState(false),[page,setPage]=useState(0);
  const serial=useRef(0),input=useRef(null),previousScope=useRef(scopeKey);
  useEffect(()=>{serial.current++;if(plan||reading)setMessage('目录、核验或编辑权限已变化，旧预览已清除，请重新预览。');setPlan(null);setReading(false);},[directory,evidence,editable,scopeKey]);
  useEffect(()=>{if(previousScope.current!==scopeKey){setText('');setMessage('工程、操作者或授权上下文已变化，请重新读取证据和清单。');previousScope.current=scopeKey;}},[scopeKey]);
  useEffect(()=>()=>{serial.current++;},[]);
  const shown=plan&&plan.baseKey===JSON.stringify(directory)&&plan.evidence===evidence&&plan.scopeKey===scopeKey?plan:null;
  const change=value=>{serial.current++;setReading(false);setText(value);setPlan(null);setMessage('清单已修改，请重新预览。');setPage(0);};
  function generate(){try{change(createMonitoringImport(directory));setMessage('已填入当前专用配置，可复制留作清单并按稳定ID修改。未绑定点保留空字符串。');}catch(error){setMessage(error.message);}}
  async function file(event){
    const chosen=event.target.files?.[0];event.target.value='';if(!chosen)return;
    const n=++serial.current;setPlan(null);setReading(true);setMessage('正在读取接入清单…');
    try{
      if(!chosen.size||chosen.size>monitoringImportMaximumBytes)throw Error('请选择非空UTF-8 JSON文件，最多512KiB。');
      const bytes=await chosen.arrayBuffer();if(n!==serial.current)return;
      const value=new TextDecoder('utf-8',{fatal:true}).decode(bytes);setText(value);setMessage(`已读取 ${chosen.name}，请预览并核对差异。`);setPage(0);
    }catch(error){if(n===serial.current){setText('');setMessage(error instanceof TypeError?'清单不是有效UTF-8文本。':error.message);}}
    finally{if(n===serial.current)setReading(false);}
  }
  function preview(){try{const next=previewMonitoringImport(text,directory,evidence);setPlan({...next,scopeKey});setPage(0);setMessage(`已生成 ${next.changes.length} 台设备的完整候选目录；尚未应用或保存。`);}catch(error){setPlan(null);setMessage(error.message);}}
  function apply(){
    if(!editable||reading||!shown)return;
    try{const next=applyMonitoringImport(shown,directory,evidence);onApply(next);setPlan(null);setMessage(`已应用 ${shown.changes.length} 台到本地待组态草稿。核对后保存设备草稿并独立发布。`);}catch(error){setPlan(null);setMessage(error.message);}
  }
  const pages=Math.max(1,Math.ceil((shown?.changes.length||0)/10)),current=Math.min(page,pages-1);
  return <section className="pc-card-checks pc-monitoring-import" aria-label="专用监视接入清单导入"><details><summary>批量导入专用监视接入清单</summary>
    <p>按稳定设备、槽与逻辑点ID录入角色、极性和业务关联。清单中列出的设备会替换其完整专用配置并置为待组态；原设备、槽、绑定和属性保留，已有槽改绑或解绑将整批拒绝。显式模块清单保持原样，新增专业类型可能需要手动启用对应模块。</p>
    <p className="pc-equipment-muted">先核验全部角色与采集来源，再预览当前工程JSON清单。最多512KiB / 128台，仅应用到本地草稿，保存及授权发布另行进行。</p>
    <div className="pc-equipment-actions"><button type="button" disabled={!editable||reading||!onCheck} onClick={onCheck}>读取导入核验证据</button><button type="button" disabled={!editable||reading} onClick={generate}>填入当前专用配置</button><button type="button" disabled={!editable||reading} onClick={()=>input.current?.click()}>选择接入清单JSON</button><input ref={input} aria-label="接入清单JSON文件" type="file" accept=".json,application/json" hidden disabled={!editable||reading} onChange={event=>void file(event)}/></div>
    <label className="pc-monitoring-import-input">接入清单JSON<textarea aria-label="接入清单JSON" rows="8" maxLength={monitoringImportMaximumBytes} spellCheck={false} disabled={!editable||reading} value={text} onChange={event=>change(event.target.value)}/></label>
    <button type="button" disabled={!editable||reading||!evidence||!text.trim()} onClick={preview}>预览接入清单差异</button>{message&&<p role="status">{message}</p>}
    {shown&&<div aria-label="接入清单差异预览"><p>{shown.changes.length} 台设备将置为待组态 · 新增 {shown.changes.reduce((sum,c)=>sum+c.newSlots.length,0)} 个槽 / {shown.changes.reduce((sum,c)=>sum+c.newBindings.length,0)} 条绑定。未列出的设备保持原配置。</p>
      <table><thead><tr><th>设备与稳定身份</th><th>专用类型</th><th>角色 / 绑定变化</th><th>完整配置前后对照</th></tr></thead><tbody>{shown.changes.slice(current*10,current*10+10).map(change=>{
        const before=change.before.auxiliaryMonitoring,after=change.after.auxiliaryMonitoring,removed=before?.signals.filter(signal=>before.profileId!==after.profileId||!after.signals.some(next=>next.role===signal.role))||[];
        return <tr key={change.equipmentId}><td><strong>{change.name}</strong><code>{change.equipmentId}</code><small>{change.before.configurationStatus==='ready'?'已组态':'待组态'} → 待组态</small></td><td>{monitoringProfile(before?.profileId)?.label||'未配置'} → {monitoringProfile(after.profileId)?.label}</td><td><small>角色 {before?.signals.length||0} → {after.signals.length}，移除角色 {removed.length}</small><small>新增槽 {change.newSlots.length}，新增绑定 {change.newBindings.length}</small><small>原槽与绑定保留；移除角色只改变专用映射</small></td><td><details><summary>核对完整专用配置差异 · {change.equipmentId}</summary><div className="pc-monitoring-import-diff"><div><strong>应用前</strong><pre>{JSON.stringify(view(change.before),null,2)}</pre></div><div><strong>应用后</strong><pre>{JSON.stringify(view(change.after),null,2)}</pre></div></div></details></td></tr>;
      })}</tbody></table>
      <div className="pc-equipment-actions"><button type="button" disabled={current===0} onClick={()=>setPage(current-1)}>上一页导入设备</button><span>第 {current+1} / {pages} 页 · 每页10台</span><button type="button" disabled={current+1>=pages} onClick={()=>setPage(current+1)}>下一页导入设备</button></div>
      <button type="button" disabled={!editable||reading} onClick={apply}>应用这{shown.changes.length}台到本地草稿</button>
    </div>}
  </details></section>;
}
