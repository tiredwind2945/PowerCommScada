import {readFile, readdir} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import path from 'node:path';
const output = path.resolve(process.argv[2] || 'web/dist');
const forbidden = /^(?:hosts\/scada\/|src\/(?:channels|points|bindings|engineering)\/|features\/(?!common\/)[^/]+\/|prototypes\/)/;
for (const host of ['forward','scada']) {
  const dir = path.join(output, host);
  const info = JSON.parse(await readFile(path.join(dir, 'web-build.json')));
  const graph = JSON.parse(await readFile(path.join(dir, 'module-graph.json')));
  if (info.hostKind !== (host === 'forward' ? 'forwardLocal' : 'scada') || info.webContractVersion !== '1') throw new Error('Wrong host/version');
  if (!graph.modules.some(name => name === 'app/AppShell.jsx')) throw new Error('Missing canonical AppShell');
  for (const name of graph.modules) {
    if (/(?:prototypeData|demo-data|demoData|(?:^|\/)dev-preview\/)/.test(name)) throw new Error('Production demo dependency: ' + name);
    if (host === 'forward' && forbidden.test(name)) throw new Error('Forward SCADA dependency: ' + name);
  }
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
  console.log(`${host}: ${graph.modules.length} production modules, ${listed.size} verified resources`);
}
