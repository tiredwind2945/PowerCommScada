import React, {useEffect, useState} from 'react';
import {PointDiagnostics} from './PointDiagnostics.jsx';
import {IdentityAuditWorkspace} from '../identity/IdentityAdmin.jsx';
import './workspace.css';
import {CurrentProjectState, useCurrentProject} from '../project/CurrentProject.jsx';
import '../../shared/ui/controls.css';

export function DiagnosticsWorkspace({context}) {
  const state = useCurrentProject(context);
  const projectId = state.project?.projectId;
  const scopedContext = {...context, projectId, activeRevisionId: state.project?.activeRevisionId};
  const [tab, setTab] = useState(context.canDiagnose ? 'point' : 'audit');
  useEffect(() => {if (context.openPoint && context.canDiagnose) {setTab('point');context.onMaintenanceTabChanged?.('point');}}, [context.openPoint?.nonce]);
  const selectedTab = context.maintenanceTab || tab;
  const current = selectedTab === 'point' && !context.canDiagnose ? 'audit' : selectedTab === 'audit' && !context.canAudit ? 'point' : selectedTab;
  return <div className="pc-maintenance">{!context.maintenanceTab && <div className="pc-maintenance-tabs pc-tabs" role="tablist" aria-label="调试维护功能">
    {[[context.canDiagnose, 'point', '点位诊断'], [context.canAudit, 'audit', '操作与事件']].filter(([allowed]) => allowed).map(([, key, title]) => <button className="pc-tab" key={key} id={`maintenance-tab-${key}`} type="button" role="tab" aria-selected={current === key} aria-controls="maintenance-content" onClick={() => setTab(key)}>{title}</button>)}
  </div>}<div id="maintenance-content" role="tabpanel" aria-label={current === 'point' ? '点位诊断' : '操作与事件'}>
    {state.loading || state.error || !projectId ? <CurrentProjectState state={state} context={context} diagnostic/> : current === 'point' ? (state.project.activeRevisionId ? <PointDiagnostics key={`${projectId}:${state.project.activeRevisionId}`} context={scopedContext}/> : <CurrentProjectState state={state} context={context} diagnostic/>) : <IdentityAuditWorkspace key={projectId} context={scopedContext}/>}
  </div></div>;
}
