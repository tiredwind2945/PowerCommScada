import React from 'react';
import {IdentityAuditWorkspace} from '../identity/IdentityAdmin.jsx';
import './workspace.css';
import {CurrentProjectState, useCurrentProject} from '../project/CurrentProject.jsx';
import {AuditPanel} from '../identity/AuditPanel.jsx';
import '../../shared/ui/controls.css';

export function DiagnosticsWorkspace({context}) {
  return context.localForward?<div className="pc-maintenance" aria-label="日志与事件"><section className="pc-iam-audit-workspace"><AuditPanel context={context}/></section></div>:<ProjectDiagnosticsWorkspace context={context}/>;
}

function ProjectDiagnosticsWorkspace({context}) {
  const state = useCurrentProject(context);
  const projectId = state.project?.projectId;
  const scopedContext = {...context, projectId, activeRevisionId: state.project?.activeRevisionId};
  return <div className="pc-maintenance" aria-label="日志与事件">
    {!context.canAudit ? <p role="status">当前业务未开放日志与事件。</p> : state.loading || state.error || !projectId ? <CurrentProjectState state={state} context={context}/> : <IdentityAuditWorkspace key={projectId} context={scopedContext}/>}
  </div>;
}
