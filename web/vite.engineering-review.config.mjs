import {defineConfig} from 'vite';
import react from '@vitejs/plugin-react';
import {scopeAuxiliaryStyles} from './features/auxiliary/scope-native-css.mjs';
export default defineConfig({
  define: {'process.env.NODE_ENV': JSON.stringify('production')},
  resolve: {dedupe: ['react', 'react-dom']},
  plugins: [react()],
  css: {postcss: {plugins: [scopeAuxiliaryStyles()]}},
  build: {emptyOutDir: true, outDir: 'dist/engineering-review',
    lib: {entry: './dev/engineering-review/entry.jsx', name: 'PowerCommEngineeringReview', formats: ['iife'], fileName: () => 'engineering-review.js', cssFileName: 'engineering-review'},
    rollupOptions: {output: {assetFileNames: 'engineering-review.[ext]'}}}
});
