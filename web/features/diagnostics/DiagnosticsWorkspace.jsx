import React, {useEffect, useState} from 'react';
import {PointDiagnostics} from './PointDiagnostics.jsx';
import {IdentityAuditWorkspace} from '../identity/IdentityAdmin.jsx';
import './workspace.css';
import {createScadaRequester} from '../../shared/http/scada-http.mjs';
import {validId} from '../identity/model.mjs';

export function DiagnosticsWorkspace({context}) {
  const [resolvedProject, setResolvedProject] = useState(''), [projectMessage, setProjectMessage] = useState('正在读取当前工程…');
  const projectId = context.openPoint?.projectId || context.projectId || resolvedProject;
  useEffect(() => {
    if (context.projectId || context.openPoint?.projectId) return;
    const controller = new AbortController();
    setResolvedProject('');setProjectMessage('正在读取当前工程…');
    createScadaRequester()('/api/v1/projects?limit=2', {signal:controller.signal}).then(body => {
      if (controller.signal.aborted) return;
      if(body.schemaVersion !== '1' || !Array.isArray(body.projects)) throw new Error('当前工程读取失败。');
      if(body.projects.length !== 1 || body.nextAfterProjectId || !validId(body.projects[0]?.projectId)) {
        setProjectMessage(body.projects.length ? '工程上下文异常，无法确定当前工程。' : '暂无可访问的工程，请先完成工程配置。');return;
      }
      setResolvedProject(body.projects[0].projectId);
    }).catch(error=>{if(!controller.signal.aborted){setProjectMessage('无法读取当前工程，请检查访问权限或重新进入页面。');if(error.status===401) context.onSessionExpired?.();}});
    return ()=>controller.abort();
  }, [context.epoch, context.projectId, context.openPoint?.projectId]);
  const scopedContext = {...context, projectId};
  const [tab, setTab] = useState(context.canDiagnose ? 'point' : 'audit');
  useEffect(() => {if (context.openPoint && context.canDiagnose) {setTab('point');context.onMaintenanceTabChanged?.('point');}}, [context.openPoint?.nonce]);
  const selectedTab = context.maintenanceTab || tab;
  const current = selectedTab === 'point' && !context.canDiagnose ? 'audit' : selectedTab === 'audit' && !context.canAudit ? 'point' : selectedTab;
  return <div className="pc-maintenance">{!context.maintenanceTab && <div className="pc-maintenance-tabs" role="tablist" aria-label="调试维护功能">
    {[[context.canDiagnose, 'point', '点位诊断'], [context.canAudit, 'audit', '操作与事件']].filter(([allowed]) => allowed).map(([, key, title]) => <button key={key} id={`maintenance-tab-${key}`} type="button" role="tab" aria-selected={current === key} aria-controls="maintenance-content" onClick={() => setTab(key)}>{title}</button>)}
  </div>}<div id="maintenance-content" role="tabpanel" aria-label={current === 'point' ? '点位诊断' : '操作与事件'}>
    {!projectId ? <p role="status">{projectMessage}</p> : current === 'point' ? <PointDiagnostics key={projectId} context={scopedContext}/> : <IdentityAuditWorkspace key={projectId} context={scopedContext}/>}
  </div></div>;
}
