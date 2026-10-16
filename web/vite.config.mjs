import {defineConfig} from 'vite';
import react from '@vitejs/plugin-react';
import {scopeAuxiliaryPrototype} from './features/auxiliary/scope-prototype-css.mjs';
export default defineConfig({
  define: {'process.env.NODE_ENV': JSON.stringify('production')},
  resolve: {dedupe: ['react', 'react-dom']},
  plugins: [react()],
  css: {postcss: {plugins: [scopeAuxiliaryPrototype()]}},
  // Qt embeds and serves this one declared worker resource; it cannot discover
  // hashed files at runtime. Keep its dependencies in the same module file.
  worker: {format: 'es', rollupOptions: {output: {
    entryFileNames: 'assets/cad-layout-worker.js', inlineDynamicImports: true
  }}},
  build: {emptyOutDir: true, outDir: 'dist/channels', lib: {entry: 'src/channels/entry.jsx', name: 'PowerCommChannelUI', formats: ['iife'], fileName: () => 'channel-ui.js', cssFileName: 'channel-ui'},
    rollupOptions: {output: {assetFileNames: 'channel-ui.[ext]'}}}
});
