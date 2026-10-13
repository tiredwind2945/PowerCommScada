import React from 'react';
export function EquipmentProjectPicker({projects,projectId,projectName,busy,visible,after,trail,onChoose,onPrevious,onNext}){
  return <div className="pc-equipment-actions"><label>工程<select aria-label="选择设备工程" value={projectId} disabled={!visible || busy} onChange={event=>onChoose(projects?.projects.find(item=>item.projectId===event.target.value) || {projectId:'',name:''})}><option value="">选择工程</option>{projectId && !projects?.projects.some(item=>item.projectId===projectId) && <option value={projectId}>{projectName || '当前工程'}</option>}{projects?.projects.map(project=><option key={project.projectId} value={project.projectId}>{project.name}</option>)}</select></label><button type="button" aria-label="上一页设备工程" disabled={!visible || busy || !trail.length} onClick={onPrevious}>‹</button><button type="button" aria-label="下一页设备工程" disabled={!visible || busy || !projects?.nextAfterProjectId} onClick={onNext}>›</button></div>;
}
export function EquipmentUnknownSave({operationId,busy,onVerify,onCopy}){
  return <div className="pc-equipment-warning"><p>操作 <code tabIndex="0" style={{userSelect:'all'}}>{operationId}</code> 尚未确认，保留原操作 ID。</p><button type="button" disabled={!onCopy} onClick={onCopy}>复制操作 ID</button><button disabled={busy} type="button" onClick={onVerify}>查询原保存操作</button></div>;
}
