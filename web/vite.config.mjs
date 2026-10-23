import {defineConfig} from 'vite';
import react from '@vitejs/plugin-react';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {scopeAuxiliaryPrototype} from './features/auxiliary/scope-prototype-css.mjs';
const root = path.dirname(fileURLToPath(import.meta.url));
const normalizedRoot = root.replaceAll('\\', '/');

// A registry is selected before Rollup traverses imports. Runtime input cannot
// cause a Forward installation to load SCADA code or developer demo fixtures.
export function hostConfig(host, outDir) {
  if (!['forward', 'scada'].includes(host)) throw new Error('Unknown Web build host');
  return defineConfig({
    root, publicDir: false,
    define: {'process.env.NODE_ENV': JSON.stringify('production'),
      __POWERCOMM_HOST_KIND__: JSON.stringify(host === 'forward' ? 'forwardLocal' : 'scada'),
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
        const forbiddenDemo = /(?:prototypeData|demo-data|demoData|(?:^|\/)dev-preview\/|\/engineering-review\/(?:main|fixtures)|\/forward\/src\/App\.jsx)/;
        for (const id of relative) {
          if (forbiddenDemo.test(id)) this.error('Developer demo included in production: ' + id);
          if (host === 'forward' && /^(?:hosts\/scada\/|src\/(?:channels|points|bindings|engineering)\/|features\/(?!common\/)[^/]+\/|prototypes\/)/.test(id))
            this.error('SCADA module included in Forward graph: ' + id);
        }
        this.emitFile({type: 'asset', fileName: 'module-graph.json', source: JSON.stringify({schemaVersion: '1', hostKind: host === 'forward' ? 'forwardLocal' : 'scada', modules: relative, assets: assets.sort()}, null, 2)});
      }
    }],
    css: {postcss: {plugins: [scopeAuxiliaryPrototype()]}},
    worker: {format: 'es', rollupOptions: {output: {entryFileNames: 'assets/cad-layout-worker.js', inlineDynamicImports: true}}},
    build: {emptyOutDir: true, outDir, manifest: true, sourcemap: false}
  });
}
export default hostConfig('scada', path.join(root, 'dist/scada'));
