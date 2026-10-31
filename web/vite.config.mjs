import {defineConfig} from 'vite';
import react from '@vitejs/plugin-react';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {scopeAuxiliaryStyles} from './features/auxiliary/scope-native-css.mjs';
import {assertProductionModules} from './scripts/module-boundaries.mjs';
const root = path.dirname(fileURLToPath(import.meta.url));
const normalizedRoot = root.replaceAll('\\', '/');

// The platform entry is fixed before Rollup traverses imports.
// Runtime input cannot select a second management application.
export function hostConfig(host, outDir) {
  if (host !== 'scada') throw new Error('Only the unified management Web is built');
  return defineConfig({
    root, publicDir: false,
    define: {'process.env.NODE_ENV': JSON.stringify('production'),
      __POWERCOMM_HOST_KIND__: JSON.stringify('scada'),
      __POWERCOMM_WEB_CONTRACT_VERSION__: JSON.stringify('1')},
    resolve: {dedupe: ['react', 'react-dom'], alias: {
      '@powercomm/host-entry': path.join(root, 'hosts', host, 'index.jsx')
    }},
    plugins: [react(), {
      name: 'host-boundary-proof',
      generateBundle(_options, bundle) {
        const modules = new Set();
        const assets = [];
        for (const [name, item] of Object.entries(bundle)) {
          assets.push(name);
          if (item.type === 'chunk') for (const id of Object.keys(item.modules)) modules.add(id.replaceAll('\\', '/'));
        }
        const relative = [...modules].map(id => id.startsWith(normalizedRoot + '/') ? id.slice(normalizedRoot.length + 1) : id).sort();
        assertProductionModules(host, relative);
        this.emitFile({type: 'asset', fileName: 'module-graph.json', source: JSON.stringify({schemaVersion: '1', hostKind: 'scada', modules: relative, assets: assets.sort()}, null, 2)});
      }
    }],
    css: {postcss: {plugins: [scopeAuxiliaryStyles()]}},
    worker: {format: 'es', rollupOptions: {output: {entryFileNames: 'assets/cad-layout-worker.js', inlineDynamicImports: true}}},
    build: {emptyOutDir: true, outDir, manifest: true, sourcemap: false}
  });
}
export default hostConfig('scada', path.join(root, 'dist/scada'));
