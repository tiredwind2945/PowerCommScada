"use strict";
const fs = require('node:fs');
const path = require('node:path');

const modules = ['acquisition','points','forwarding','configuration','communication','monitoring',
  'equipment','screens','alarms','history','control','identity','pointDiagnostics'];
function controllerSource() {
  const webRoot = path.join(__dirname, '../../web');
  const imports = new Set();
  const bindings = (names, writable = []) => `Object.defineProperties(globalThis, {
    ${names.map(name => `${name}: {get: () => ${name}}`).concat(
      writable.map(name => `${name}: {get: () => ${name}, set: value => { ${name} = value; }}`)).join(',\n')}
  });`;
  function instrument(relative, marker, source) {
    const file = path.join(webRoot, relative);
    const code = fs.readFileSync(file, 'utf8').replace(/^import \{([^}]+)\} from '([^']+)';\n/gm, (_, names, specifier) => {
      if (!['mountEngineeringWorkspace', 'mountOpsWorkspace'].includes(names)) {
        imports.add(`import {${names}} from ${JSON.stringify(path.resolve(path.dirname(file), specifier))};`);
      }
      return '';
    });
    if (!code.includes(marker)) throw Error(`Missing fixture hook in ${relative}`);
    return code.replace('export function ', 'function ').replace(marker, source + '\n' + marker);
  }
  // Bind white-box assertions to the real factory scopes in this VM only.
  const engineering = instrument('workspaces/engineering/controller.js', '  return {canNavigate, leave,', `
    Object.defineProperty(globalThis, 'engineeringState', {get: () => engineering});
    ${bindings(['adoptEngineeringDraft', 'applySimpleTask', 'canSelectEngineeringView', 'engineeringPendingChanged', 'flowFailure', 'openAuxiliaryEngineering',
      'pollSimplePublication', 'prepareSimplePublication', 'publishSimpleConfiguration', 'renderEngineering',
      'renderEngineeringView', 'renderSimpleEngineering', 'singlePageEngineering', 'stopSimplePolling'], ['forwardingLeaveHandler'])}
  `);
  const ops = instrument('workspaces/ops/controller.js', '  return {reset, suspend,', `
    Object.defineProperty(globalThis, 'opsState', {get: () => state});
    ${bindings(['openHistory', 'returnToDevice'])}
  `);
  const host = instrument('hosts/scada/controller.js', '  update(initial);', `
    const ui = views;
    Object.defineProperty(state, 'engineering', {get: () => globalThis.engineeringState});
    ${bindings(['activeModules', 'callbacks', 'canNavigate', 'deactivate', 'dispose', 'navigate',
      'renderRoute', 'state', 'ui', 'update'], ['currentPath', 'sessionBusiness'])}
  `);
  const dependencies = [...imports].join('\n');
  const names = [...dependencies.matchAll(/import\s*\{([^}]+)\}/g)]
    .flatMap(match => match[1].split(',').map(name => name.trim()));
  const {buildSync} = require(require.resolve('esbuild', {paths:[webRoot]}));
  const bundled = buildSync({stdin:{contents:dependencies + `\nexport {${names.join(',')}};`, resolveDir:webRoot},
    bundle:true, write:false, format:'iife', globalName:'controllerDependencies', platform:'browser',
    logLevel:'silent'}).outputFiles[0].text;
  return `${bundled}\nconst {${names.join(',')}} = controllerDependencies;\n${engineering}\n${ops}\n${host}
globalThis.addEventListener ??= window.addEventListener.bind(window);
globalThis.removeEventListener ??= () => {};
globalThis.setTimeout ??= window.setTimeout.bind(window);
globalThis.clearTimeout ??= window.clearTimeout?.bind(window) ?? (() => {});
mountScadaController({...controllerInitial, views:{reset(){}, dispose(){}, ...controllerInitial.views}});
`;
}
function initialController({element, session, window, views = {}, workspace = 'engineering', onSessionExpired}) {
  const initial = {container:{querySelector:element, toggleAttribute() {}}, views, session, workspace, visible:true,
    context:{modules, workspaces:session.availableWorkspaces || [], requestGeneration:1},
    onSessionExpired: onSessionExpired || (() => {window.location.pathname='/login';}),
    onNavigate(path) {window.location.pathname=path; initial.workspace=path.slice(1);
      initial.visible=['ops','engineering','diagnostics'].includes(initial.workspace);
      // runInContext's update reads this same initial object, just as AppShell
      // supplies the accepted route back to a mounted host.
      initial.update?.(initial);
    }};
  return initial;
}
module.exports = {controllerSource, initialController, modules};
