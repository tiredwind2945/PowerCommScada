#!/usr/bin/env node
// Production SCADA host and runtime workspaces with isolated read-only HTTP/socket fixtures.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const http = require('node:http');
const os = require('node:os');
const {build} = require(require.resolve('esbuild', {paths: [path.resolve(__dirname, '../../web')]}));
const {chromium} = require('playwright');
const {openRuntimePointTable} = require('./runtime_point_views.cjs');
const root = path.resolve(__dirname, '../..');

(async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'runtime-workspace-'));
  let server, browser;
  try {
    fs.writeFileSync(path.join(dir, 'entry.jsx'), `
import {mountScadaController} from ${JSON.stringify(path.join(root, 'web/hosts/scada/controller.js'))};
import {createScadaViews} from ${JSON.stringify(path.join(root, 'web/hosts/scada/views.jsx'))};
import template from ${JSON.stringify(path.join(root, 'web/hosts/scada/workspace.html'))};
import ${JSON.stringify(path.join(root, 'web/hosts/scada/scada.css'))};
const container = document.getElementById('root');
container.className = 'scada-workspace';
container.innerHTML = template;
const props = {visible:true, workspace:'ops', session:{user:{userId:'user'}, csrfToken:'fixture'},
  context:{business:'forward', modules:['monitoring'], requestGeneration:1, workspaces:[{entryPath:'/ops'}]}};
const surface = mountScadaController({container, views:createScadaViews(container), ...props});
window.fixture.setActive = visible => surface.update({...props, visible});
`);
    await build({entryPoints: [path.join(dir, 'entry.jsx')], bundle: true, outfile: path.join(dir, 'app.js'), format: 'iife', platform: 'browser', external: ['/assets/*'],
      loader: {'.svg': 'text', '.png': 'dataurl', '.html': 'text'}, define: {'import.meta.glob': 'testAssets'}, banner: {js: 'const testAssets=()=>({});'}, logLevel: 'silent'});
    server = http.createServer((req, res) => {
      const asset = ['/app.js', '/app.css'].includes(req.url) ? req.url.slice(1) : null;
      res.setHeader('content-type', asset ? asset.endsWith('.js') ? 'application/javascript' : 'text/css' : 'text/html');
      res.end(asset ? fs.readFileSync(path.join(dir, asset)) : '<link rel="stylesheet" href="/app.css"><div id="root"></div><script src="/app.js"></script>');
    });
    await new Promise((resolve, reject) => server.once('error', reject).listen(0, '127.0.0.1', resolve));
    browser = await chromium.launch({headless: true, executablePath: process.env.CHROME_PATH || '/usr/bin/google-chrome'});
    const channelKey = Buffer.from(JSON.stringify(['node', 'channel'])).toString('base64url');
    const points = [{pointId:'p-000', name:'点0', unit:'', valueKind:'analog', metadataRevisionId:'r',
      metadataUnavailable:false, sourceStatus:'active', sources:[{nodeId:'node', channelId:'channel', bindingId:'b-0', enabled:true}],
      canReadRealtime:true, canReadHistory:false, historySources:[], historyRecording:'unsupported'}];
    const page = await browser.newPage({viewport: {width: 1366, height: 900}});
    const requests = [], errors = [];
    page.on('pageerror', error => errors.push(error.message));
    await page.clock.install();
    await page.addInitScript(() => {
      const fixture = window.fixture = {sockets: [], setActive: null};
      fixture.states = (references, value = 12.25) => ({schemaVersion: 1, projectId: 'p', points: references.map(ref => ({...ref, availability: 'current', state: {
        schemaVersion: 1, projectId: 'p', nodeId: 'node', instanceId: 'instance', configRevision: 'r', streamId: 'stream', sessionEpoch: '1', nextSequence: '2', availability: 'current',
        point: {pointId: ref.pointId, channelId: 'channel', bindingId: 'b-' + Number(ref.pointId.slice(2)), sourceGeneration: '1', value: {kind: 'float64', value},
          quality: {validity: 'good', freshness: 'fresh', test: false, substituted: false, raw: null}, sourceTime: null, receivedTime: {seconds: '1', nanos: 0}}
      }}))});
      window.WebSocket = class {
        handlers = {}; closed = false; sequence = 1;
        constructor(url) {
          this.references = JSON.parse(new URL(url).searchParams.get('points'));fixture.sockets.push(this);
          queueMicrotask(() => this.update(12.25));
        }
        addEventListener(name, handler) {(this.handlers[name] ||= []).push(handler);}
        emit(name, event) {for (const handler of this.handlers[name] || []) handler(event);}
        update(value) {if (!this.closed) {const states=fixture.states(this.references,value);for(const item of states.points)item.state.nextSequence=String(this.sequence+1);this.sequence++;this.emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'PointStates',states})});}}
        close(code = 1000) {if (this.closed) return;this.closed = true;this.emit('close', {code});}
      };
      fixture.visibility = hidden => {
        Object.defineProperty(document, 'hidden', {configurable: true, value: hidden});
        Object.defineProperty(document, 'visibilityState', {configurable: true, value: hidden ? 'hidden' : 'visible'});
        document.dispatchEvent(new Event('visibilitychange'));
        window.dispatchEvent(new Event(hidden ? 'blur' : 'focus'));
      };
    });
    await page.route('**/api/**', async route => {
      const url = new URL(route.request().url()), p = url.pathname, fields = url.searchParams;
      requests.push(p + '?' + fields);
      assert.equal(route.request().method(), 'GET', 'the fixture must only read');
      const json = body => route.fulfill({json: body});
      if (p === '/api/v1/projects') return json({schemaVersion: '1', projects: [{projectId: 'p', name: '测试', status: 'active', activeRevisionId: 'r'}], nextAfterProjectId: null});
      if (p === '/api/v1/runtime/catalog/projects') return json({schemaVersion: 1, purpose: 'realtime', projects: [{projectId: 'p', name: '测试', status: 'active', activeRevisionId: 'r'}], nextAfterProjectId: null});
      if (p === '/api/v1/runtime/catalog/channels') return json({schemaVersion: 1, purpose: 'realtime', projectId: 'p', activeRevisionId: 'r', channels: [{channelKey, nodeId: 'node', channelId: 'channel', name: '测试通道', archived: false}], nextAfterChannelKey: null});
      if (p === '/api/v1/runtime/catalog/points') {
        let selected = points.filter(point => !fields.get('q') || point.name.includes(fields.get('q')));
        if (fields.get('afterPointId')) selected = selected.slice(selected.findIndex(point => point.pointId === fields.get('afterPointId')) + 1);
        const limit = Number(fields.get('limit')), rows = selected.slice(0, limit);
        return json({schemaVersion: 1, purpose: 'realtime', projectId: 'p', activeRevisionId: 'r', indexFingerprint: 'a'.repeat(64), points: fields.get('indexOnly') ? rows.map(({pointId}) => ({pointId})) : rows, nextAfterPointId: selected.length > limit ? rows.at(-1).pointId : null});
      }
      if (p === '/api/v1/realtime/points/set') return json(await page.evaluate(references => window.fixture.states(references), JSON.parse(fields.get('points'))));
      if (p === '/api/v1/forwarding/runtime') return json({schemaVersion: 1, projectId: 'p', revisionId: 'r', nodes: []});
      if (p === '/api/v1/forwarding/published') return json({schemaVersion: 1, projectId: 'p', revisionId: 'r', revisionRowVersion: '1', configurationRowVersion: '1', contentSha256: 'a'.repeat(64), configuration: {schemaVersion: 2, projectId: 'p', destinations: [], mappings: [], iec104Ranges: []}});
      if (p === '/api/v1/engineering/published/page') return json({schemaVersion: '1', projectId: 'p', projectName: '测试', revisionId: 'r', revisionRowVersion: '1', nodeActualStatus: 'not_verified', channels: [], points: [], directory: null, pointCount: 0, nextAfterPointId: null, filter: {channelId: '', equipmentId: '', text: ''}});
      return route.fulfill({status: 404, json: {message: 'not in fixture'}});
    });
    await page.goto(`http://127.0.0.1:${server.address().port}/ops`);
    page.setDefaultTimeout(12000);
    const row = await openRuntimePointTable(page, '点0').catch(async error=>{console.error((await page.locator('body').innerText()).slice(0,600),requests,errors);throw error;});
    await page.getByRole('row', {name:'点0，当前有效', exact:true}).waitFor();
    await row.press('Enter');
    const details=page.getByRole('region',{name:'点位详情',exact:true});
    await details.getByText('12.25',{exact:true}).waitFor();
    await details.getByText('高级信息与稳定 ID',{exact:true}).click();
    await details.getByText('r',{exact:true}).waitFor();
    await page.evaluate(() => window.fixture.sockets.find(socket=>!socket.closed&&socket.references.some(ref=>ref.pointId==='p-000')).update(23.75));
    await page.clock.runFor(500);
    await details.getByText('23.75', {exact:true}).waitFor();
    await page.getByRole('button', {name:'关闭点位详情', exact:true}).click();
    await page.evaluate(() => window.fixture.sockets.find(socket=>!socket.closed&&socket.references.some(ref=>ref.pointId==='p-000')).close());
    await page.getByRole('row', {name:/^点0，.*待同步/}).waitFor();
    await page.clock.runFor(2000);
    await page.getByRole('row', {name:'点0，当前有效', exact:true}).waitFor();
    await page.evaluate(() => window.fixture.setActive(false));
    await page.waitForFunction(() => window.fixture.sockets.every(socket => socket.closed));
    assert.deepEqual(errors, []);
    console.log('PASS formal runtime point table: overview, latest values, exact details, reconnect and workspace cleanup.');
    await page.close();
  } finally {
    await browser?.close();
    if (server?.listening) await new Promise(resolve => server.close(resolve));
    fs.rmSync(dir, {recursive: true, force: true});
  }
})().catch(error => {console.error(error);process.exitCode = 1;});
