import ForwardWorkspace from './ForwardWorkspace.jsx';

export const navigation = [
  {id: 'home', group: 'runtime', label: '运行总览', path: '/', module: 'localRuntime'},
  {id: 'acquisition', group: 'runtime', label: '采集通道', path: '/acquisition', module: 'acquisition'},
  {id: 'points', group: 'runtime', label: '点位查询', path: '/points', module: 'points'},
  {id: 'forwarding', group: 'runtime', label: '转发通道', path: '/forwarding', module: 'forwarding'},
  {id: 'status', group: 'maintenance', label: '通信维护', path: '/communication', module: 'communication'},
  {id: 'logs', group: 'maintenance', label: '日志与审计', path: '/logs', module: 'localLogs'},
  {id: 'settings', group: 'configuration', label: '配置管理', path: '/configuration', module: 'configuration'},
];

export default Object.freeze({
  hostKind: 'forwardLocal', webContractVersion: '1', authKind: 'bearerToken', productName: 'PowerComm',
  Workspace: ForwardWorkspace, workspacePaths: ['/'], navigation,
  modules: ['acquisition', 'points', 'forwarding', 'configuration', 'communication', 'localRuntime', 'localLogs', 'localQueues', 'localStorage'],
  documentRoutes: ['/', '/login', '/workspaces', ...navigation.filter(item => item.path !== '/').map(item => item.path)],
});
