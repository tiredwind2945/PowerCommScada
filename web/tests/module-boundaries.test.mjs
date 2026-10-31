import test from 'node:test';
import assert from 'node:assert/strict';
import {readdir} from 'node:fs/promises';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {build} from 'esbuild';
import {assertProductionModules} from '../scripts/module-boundaries.mjs';

test('both production hosts reject review sources, fixtures and preview assets', () => {
  for (const host of ['forward', 'scada']) {
    for (const source of ['prototypes/aux-control-review/runtime.mjs',
      'prototypes/aux-control-review/assets/brand.png?url',
      'src/engineering-review/NewProject.jsx', 'dev-preview/main.jsx',
      'forward/src/data/prototypeData.js', 'src\\engineering-review\\review-model.mjs']) {
      assert.throws(() => assertProductionModules(host, [source]), /demo included/);
    }
  }
  assert.doesNotThrow(() => assertProductionModules('scada', [
    'features/auxiliary/native/runtime.mjs', 'workspaces/engineering/EquipmentWorkspace.jsx']));
  for (const source of ['features/auxiliary/native/runtime.mjs',
    'features/central/Overview.jsx', 'features/ems/Overview.jsx', 'workspaces/ops/MonitorWorkspace.jsx']) {
    assert.throws(() => assertProductionModules('forward', [source]), /SCADA module/);
  }
});

test('shared equipment modules have no dependency on business pages or workspace assembly', async () => {
  const root = fileURLToPath(new URL('..', import.meta.url));
  const directory = path.join(root, 'features/equipment');
  const entryPoints = (await readdir(directory)).filter(name => /\.(?:mjs|jsx)$/.test(name))
    .map(name => path.join(directory, name));
  const result = await build({absWorkingDir: root, entryPoints, bundle: true,
    outdir: 'unused-boundary-proof', write: false, metafile: true,
    loader: {'.css': 'empty'}, logLevel: 'silent'});
  for (const source of Object.keys(result.metafile.inputs)) {
    assert.doesNotMatch(source.replaceAll('\\', '/'),
      /^(?:features\/(?:auxiliary|central|ems)\/|workspaces\/|hosts\/|prototypes\/|src\/engineering-review\/)/,
      source);
  }
});

test('unified product graph excludes every retired local management page',()=>{
  for(const source of ['hosts/forward/ForwardWorkspace.jsx','forward/src/features/management/ManagementWorkspace.jsx','forward/src/api/management.js'])
    assert.throws(()=>assertProductionModules('scada',[source]),/Retired local/);
});
