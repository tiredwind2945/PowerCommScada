import {readFile, readdir, access} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import path from 'node:path';
import {assertProductionModules} from './module-boundaries.mjs';
const output = path.resolve(process.argv[2] || 'web/dist');
try {await access(path.join(output,'forward')); throw Error('Obsolete Forward Web artifact is present');}
catch(error) {if(error.code !== 'ENOENT') throw error;}
for (const host of ['scada']) {
  const dir = path.join(output, host);
  const info = JSON.parse(await readFile(path.join(dir, 'web-build.json')));
  const graph = JSON.parse(await readFile(path.join(dir, 'module-graph.json')));
  if (info.hostKind !== (host === 'forward' ? 'forwardLocal' : 'scada') || info.webContractVersion !== '1') throw new Error('Wrong host/version');
  if (!graph.modules.some(name => name === 'app/AppShell.jsx')) throw new Error('Missing canonical AppShell');
  assertProductionModules(host, graph.modules);
  const listed = new Set();
  for (const item of info.assets) {
    if (!/^\/(?!\/)(?!.*(?:\.\.|\\))[^?#]+$/.test(item.url) || listed.has(item.url) || !item.mimeType) throw new Error('Invalid/duplicate asset');
    listed.add(item.url);
    const digest = createHash('sha256').update(await readFile(path.join(dir, item.url.slice(1)))).digest('hex');
    if (digest !== item.sha256) throw new Error('Resource digest mismatch');
  }
  async function scan(current, prefix = '') {
    for (const entry of await readdir(current, {withFileTypes: true})) {
      const name = path.posix.join(prefix, entry.name);
      if (entry.isDirectory()) await scan(path.join(current, entry.name), name);
      else if (!['web-build.json','module-graph.json'].includes(name) && !name.startsWith('.vite/') && !listed.has('/' + name)) throw new Error('Unlisted installed file: ' + name);
    }
  }
  await scan(dir);
  if (host === 'forward' && info.documentRoutes.includes('/ops')) throw new Error('SCADA route installed on Forward');
  if (host === 'scada' && !listed.has('/assets/cad-layout-worker.js')) throw new Error('Missing CAD worker');
  if (host === 'scada' && !listed.has('/assets/site-inspect-worker.js')) throw new Error('Missing site GLB worker');
  console.log(`${host}: ${graph.modules.length} production modules, ${listed.size} verified resources`);
}
