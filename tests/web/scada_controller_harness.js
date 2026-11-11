"use strict";
const fs = require('node:fs');
const path = require('node:path');

const modules = ['acquisition','points','forwarding','configuration','communication','monitoring',
  'equipment','screens','alarms','history','control','identity','pointDiagnostics'];
function controllerSource() {
  const source = fs.readFileSync(path.join(__dirname, '../../web/hosts/scada/controller.js'), 'utf8');
  const opening = 'export function mountScadaController({container, views: ui, ...initial}) {';
  const start = source.indexOf(opening);
  const end = source.lastIndexOf('  return {update, canNavigate, deactivate, dispose};');
  if (start < 0 || end < start) throw Error('SCADA controller factory contract changed');
  // Flatten only the factory boundary for its existing white-box VM assertions;
  // production still has a scoped mount with no exported application state.
  const imports = source.slice(0, start).match(/^import .*;$/gm).join('\n');
  const names = [...imports.matchAll(/import\s*\{([^}]+)\}/g)].flatMap(match => match[1].split(',').map(name=>name.trim()));
  const {buildSync} = require(require.resolve('esbuild', {paths:[path.join(__dirname,'../../web')]}));
  const dependencies = buildSync({stdin:{contents:imports+`\nexport {${names.join(',')}};`,resolveDir:path.join(__dirname,'../../web/hosts/scada')},bundle:true,write:false,format:'iife',globalName:'controllerDependencies',platform:'browser',logLevel:'silent'}).outputFiles[0].text;
  return dependencies + `\nconst {${names.join(',')}} = controllerDependencies;\nconst initial = controllerInitial; const container = initial.container;
let ui = Object.assign({reset(){}, dispose(){}}, initial.views);
` + source.slice(start + opening.length, end);
}
function initialController({element, session, window, views = {}, workspace = 'engineering', onSessionExpired}) {
  const initial = {container:{querySelector:element}, views, session, workspace, visible:true,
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
