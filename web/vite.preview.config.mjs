import {defineConfig} from 'vite';
import react from '@vitejs/plugin-react';
import {fileURLToPath} from 'node:url';
export default defineConfig({
  root: fileURLToPath(new URL('./dev/preview', import.meta.url)), publicDir: false,
  resolve: {dedupe: ['react','react-dom']}, plugins: [react()],
  build: {outDir: '../../dist/dev-preview', emptyOutDir: true},
  server: {host: '127.0.0.1'},
});
