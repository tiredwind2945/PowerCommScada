import React from 'react';
import {CadEngineeringPanel} from './../../features/screens/engineering/CadEngineeringPanel.jsx';
export function EquipmentPlacement({context}){
  if(!context.visible&&!context.pending)return null;
  const project=context.project,revisionId=context.readOnly?project?.activeRevisionId:context.revisionId;
  return <section className="eg-equipment-placement pc-module-page" hidden={!context.visible}><header className="ps-preview-bar pc-module-header"><div className="placement-context"><h1>设备位置</h1><p>{context.openReference?.equipmentName||context.openReference?.equipmentId||'选择设备'}</p><p>{context.readOnly?'已发布配置 · 只读':'编辑草稿'} · {revisionId||'未选择版本'}</p></div><div>{context.readOnly&&<button type="button" disabled={!project||context.locked||!context.canStartEditing} onClick={context.onStartEditing}>开始编辑并调整位置</button>}{context.openReference?.equipmentId&&<button type="button" disabled={context.locked||context.pending} onClick={context.onReturn}>返回设备详情</button>}</div></header>
    <div className="pc-module-body pc-module-body--inset">
    {context.openReference?.revisionId&&project?.activeRevisionId!==context.openReference.revisionId&&<p role="status">工程已换版，正在按设备稳定身份重新核对当前位置。</p>}
    {revisionId&&<CadEngineeringPanel key={`${context.epoch}:${project.projectId}:${revisionId}:${context.readOnly}`} context={{...context,projectId:project.projectId,revisionId,placement:true}} onPendingChange={context.onPendingChange} onSaved={context.onSaved}/>}
    </div>
  </section>;
}
