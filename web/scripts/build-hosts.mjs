import {build} from 'vite';
import {hostConfig} from '../vite.config.mjs';
import {readFile, writeFile, mkdir, readdir, copyFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {execFileSync} from 'node:child_process';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const args = process.argv.slice(2);
let output = path.join(root, 'dist');
for (let i = 0; i < args.length; i++) {
  if (args[i] !== '--outDir' || !args[i + 1]) throw new Error('Usage: build-hosts.mjs [--outDir directory]');
  output = path.resolve(args[++i]);
}
const mime = {'.html':'text/html; charset=utf-8','.js':'text/javascript; charset=utf-8','.json':'application/json; charset=utf-8','.css':'text/css; charset=utf-8','.svg':'image/svg+xml','.png':'image/png','.jpg':'image/jpeg','.jpeg':'image/jpeg','.webp':'image/webp','.gif':'image/gif','.woff2':'font/woff2','.txt':'text/plain; charset=utf-8'};
const escape = text => text.replaceAll('&', '&amp;').replaceAll('"', '&quot;').replaceAll('<', '&lt;');
async function files(dir, prefix = '') {
  const result = [];
  for (const item of await readdir(dir, {withFileTypes: true})) {
    const name = path.posix.join(prefix, item.name);
    if (item.isDirectory()) result.push(...await files(path.join(dir, item.name), name));
    else if (item.isFile()) result.push(name);
    else throw new Error('Non-regular Web resource: ' + name);
  }
  return result.sort();
}
for (const host of ['forward', 'scada']) {
  const dir = path.join(output, host);
  await build({...hostConfig(host, dir), configFile: false});
  if (host === 'scada') {
    // These are production home/navigation assets; there is no publicDir copy
    // from a second application or from a developer fixture tree.
    const source = path.join(root, 'shell/assets');
    await mkdir(path.join(dir, 'assets/home'), {recursive: true});
    for (const name of (await readdir(source)).filter(name => /\.(?:png|svg|txt)$/.test(name))) await copyFile(path.join(source, name), path.join(dir, 'assets/home', name));
  }
  const assets = [];
  for (const name of await files(dir)) {
    if (name.startsWith('.vite/') || name === 'module-graph.json') continue;
    const type = mime[path.extname(name)];
    if (!type) throw new Error('Unregistered MIME: ' + name);
    assets.push({url: '/' + name, mimeType: type, sha256: createHash('sha256').update(await readFile(path.join(dir, name))).digest('hex')});
  }
  const info = {schemaVersion: '1', webContractVersion: '1', hostKind: host === 'forward' ? 'forwardLocal' : 'scada',
    modules: host === 'forward' ? ['acquisition','points','forwarding','configuration','communication','localRuntime','localLogs','localQueues','localStorage'] : ['acquisition','points','forwarding','configuration','communication','monitoring','equipment','screens','alarms','history','control','identity','pointDiagnostics'],
    documentRoutes: host === 'forward' ? ['/','/login','/workspaces','/acquisition','/points','/forwarding','/communication','/logs','/configuration'] : ['/','/login','/workspaces','/ops','/engineering','/diagnostics','/password'], assets};
  await writeFile(path.join(dir, 'web-build.json'), JSON.stringify(info, null, 2) + '\n');
}
const scada = path.join(output, 'scada');
const embedded = (await files(scada)).filter(name => !name.startsWith('.vite/') && name !== 'module-graph.json');
await writeFile(path.join(output, 'powercomm_web.qrc'), '<RCC><qresource prefix="/powercommscada/web">\n' + embedded.map(name => `<file alias="${escape(name)}">${escape(path.join(scada, name))}</file>`).join('\n') + '\n</qresource></RCC>\n');
execFileSync(process.execPath, [path.join(root, 'scripts/verify-host-builds.mjs'), output], {stdio: 'inherit'});
console.log('Unified Web resources: ' + output);
