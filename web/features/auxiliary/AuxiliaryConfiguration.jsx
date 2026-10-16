import React,{useState} from 'react';
import {auxiliaryModules,enabledModulesFor,moduleFor} from './model.mjs';
import {AuxiliaryView} from './AuxiliaryView.jsx';
export function AuxiliaryConfiguration({directory,revisionId,editable,onChange}){
  const [preview,setPreview]=useState(false),enabled=enabledModulesFor(directory),explicit=!!directory.auxiliaryPresentation;
  return <section className="pc-aux-configuration" aria-label="辅控模块配置"><div className="pc-equipment-subheading"><h3>辅控固定业务页面</h3><button type="button" onClick={()=>setPreview(value=>!value)}>{preview?'收起页面预览':'预览本地配置'}</button></div>
    <p>选择要交付的业务模块，再配置设备类型与点位绑定。{explicit?'当前使用明确的模块清单。':'当前沿用设备类别自动显示；修改选择后保存为明确的模块清单。'}</p>
    <div className="pc-aux-module-options">{auxiliaryModules.map(module=>{const count=directory.equipment.filter(device=>moduleFor(device)===module.id).length;return <label key={module.id}><input type="checkbox" disabled={!editable} checked={enabled.includes(module.id)} onChange={event=>onChange({...directory,auxiliaryPresentation:{schemaVersion:1,enabledModules:auxiliaryModules.filter(item=>item.id===module.id?event.target.checked:enabled.includes(item.id)).map(item=>item.id)}})}/><span><strong>{module.label}</strong><small>{count} 台设备 · {module.description}</small></span></label>;})}</div>
    {explicit&&<button type="button" disabled={!editable} onClick={()=>{const next=structuredClone(directory);delete next.auxiliaryPresentation;onChange(next);}}>恢复按设备类别自动显示</button>}
    <p className="pc-equipment-muted">取消模块只调整固定页面展示，设备、采集、历史和告警继续保留；告警中心仍显示全站相关告警。启用但无设备的模块保留空入口。修改保存到草稿并发布后生效。</p>
    {preview&&<div className="pc-aux-local-preview"><p role="status">本地配置预览 · 以当前表单为准 · 不读取现场值</p><AuxiliaryView directory={directory} revisionId={revisionId} projectName="辅控配置预览" preview/></div>}
  </section>;
}
