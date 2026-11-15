import ScadaWorkspace from './ScadaWorkspace.jsx';

export const modules = Object.freeze(['acquisition', 'points', 'forwarding', 'configuration',
  'communication', 'monitoring', 'equipment', 'screens', 'alarms', 'history', 'control',
  'identity', 'pointDiagnostics']);
export default Object.freeze({
  hostKind: 'scada', webContractVersion: '1', authKind: 'sessionCookie',
  Workspace: ScadaWorkspace, modules,
  documentRoutes: ['/', '/login', '/workspaces', '/password', '/ops', '/engineering', '/diagnostics', '/system-info'],
  workspacePaths: ['/ops', '/engineering', '/diagnostics', '/system-info'],
});
