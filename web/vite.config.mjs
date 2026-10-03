import {defineConfig} from 'vite';
import react from '@vitejs/plugin-react';
export default defineConfig({
  define: {'process.env.NODE_ENV': JSON.stringify('production')},
  resolve: {dedupe: ['react', 'react-dom']},
  plugins: [react()],
  build: {emptyOutDir: true, outDir: 'dist/channels', lib: {entry: 'src/channels/entry.jsx', name: 'PowerCommChannelUI', formats: ['iife'], fileName: () => 'channel-ui.js', cssFileName: 'channel-ui'},
    rollupOptions: {output: {assetFileNames: 'channel-ui.[ext]'}}}
});
