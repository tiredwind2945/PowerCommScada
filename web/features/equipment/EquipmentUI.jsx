import React, {useEffect} from 'react';
export function EquipmentProjectPicker({projects,projectId,busy,visible,after,onChoose}){
  const unique = projects?.projects.length === 1 && !projects.nextAfterProjectId && !after;
  useEffect(() => {if (visible && !busy && !projectId && unique) onChoose(projects.projects[0]);}, [visible, busy, projectId, unique, projects, onChoose]);
  if (!visible || projectId) return null;
  return <p className="pc-equipment-muted" role="status">{busy || !projects ? '正在核验工程状态…' : unique ? '正在读取设备目录…' : projects.projects.length || projects.nextAfterProjectId ? '工程上下文不唯一，请联系管理员核查。' : '当前没有可读取的工程，请检查配置和权限。'}</p>;
}
export function EquipmentUnknownSave({operationId,busy,onVerify,onCopy}){
  return <div className="pc-equipment-warning"><p>操作 <code tabIndex="0" style={{userSelect:'all'}}>{operationId}</code> 尚未确认，保留原操作 ID。</p><button type="button" disabled={!onCopy} onClick={onCopy}>复制操作 ID</button><button disabled={busy} type="button" onClick={onVerify}>查询原保存操作</button></div>;
}
