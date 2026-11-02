// Shared by Rollup and installed-resource verification.
export function assertProductionModules(host, modules) {
  if (!['forward', 'scada'].includes(host)) throw new Error('Unknown Web build host');
  for (const module of modules) {
    const id = module.replaceAll('\\', '/').split('?')[0];
    if (/(?:^|\/)(?:dev|prototypes|dev-preview|src\/engineering-review)\//.test(id)
        || /(?:prototypeData|demo-data|demoData|\/forward\/src\/App\.jsx)/.test(id)) {
      throw new Error('Developer demo included in production: ' + module);
    }
    if (/^src\//.test(id)) throw new Error('Retired production source directory: ' + module);
    if (host === 'scada' && /^(?:hosts\/forward\/|forward\/src\/)/.test(id)) {
      throw new Error('Retired local management page included in unified Web: ' + module);
    }
    if (host === 'forward'
        && /^(?:hosts\/scada\/|workspaces\/|src\/(?:channels|points|bindings|engineering)\/|features\/(?!common\/)[^/]+\/)/.test(id)) {
      throw new Error('SCADA module included in Forward graph: ' + module);
    }
  }
}
