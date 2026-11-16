#!/usr/bin/env node
// Real shell and realtime workspace; isolated HTTP/socket peers and virtual time.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const http = require('node:http');
const os = require('node:os');
const {build} = require(require.resolve('esbuild', {paths: [path.resolve(__dirname, '../../web')]}));
const {chromium} = require('playwright');
const root = path.resolve(__dirname, '../..');

(async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'realtime-visibility-'));
  let server, browser;
  try {
    fs.writeFileSync(path.join(dir, 'entry.jsx'), `
import React from ${JSON.stringify(path.join(root, 'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root, 'web/node_modules/react-dom/client.js'))};
import AppShell from ${JSON.stringify(path.join(root, 'web/app/AppShell.jsx'))};
import {RealtimeDataWorkspace} from ${JSON.stringify(path.join(root, 'web/features/data/RealtimeDataWorkspace.jsx'))};
function Workspace({context, visible, onSessionExpired}) {
  const [active, setActive] = React.useState(true);
  window.fixture.setActive = setActive;
  return <RealtimeDataWorkspace context={{...context, epoch:context.requestGeneration, visible:visible && active, actorUserId:'user', onSessionExpired}}/>;
}
const registry = {hostKind:'scada', authKind:'sessionCookie', webContractVersion:'1', workspacePaths:['/ops'], documentRoutes:['/','/ops','/login','/workspaces','/password'], modules:['monitoring'], Workspace};
createRoot(document.getElementById('root')).render(<AppShell registry={registry}/>);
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
    const points = Array.from({length: 225}, (_, n) => ({pointId: `p-${String(n).padStart(3, '0')}`, name: `点${n}`, unit: '', valueKind: 'analog',
      metadataRevisionId: 'r', metadataUnavailable: false, sourceStatus: 'active', sources: [{nodeId: 'node', channelId: 'channel', bindingId: `b-${n}`, enabled: true}],
      canReadRealtime: true, canReadHistory: false, historySources: [], historyRecording: 'unsupported'}));
    for (const business of ['forward', 'auxiliary', 'central']) {
      const page = await browser.newPage({viewport: {width: 1366, height: 900}});
      const requests = [], errors = [];
      let authzVersion = '1', denied = false;
      page.on('pageerror', error => errors.push(error.message));
      await page.clock.install();
      await page.addInitScript(({channelKey}) => {
        sessionStorage.setItem('forward-runtime:p:r', JSON.stringify({channelKey}));
        const fixture = window.fixture = {sockets: [], setActive: null};
        fixture.states = (references, value = 12.25) => ({schemaVersion: 1, projectId: 'p', points: references.map(ref => ({...ref, availability: 'current', state: {
          schemaVersion: 1, projectId: 'p', nodeId: 'node', instanceId: 'instance', configRevision: 'r', streamId: 'stream', sessionEpoch: '1', nextSequence: '2', availability: 'current',
          point: {pointId: ref.pointId, channelId: 'channel', bindingId: 'b-' + Number(ref.pointId.slice(2)), sourceGeneration: '1', value: {kind: 'float64', value},
            quality: {validity: 'good', freshness: 'fresh', test: false, substituted: false, raw: null}, sourceTime: null, receivedTime: {seconds: '1', nanos: 0}}
        }}))});
        window.WebSocket = class {
          handlers = {}; closed = false;
          constructor(url) {
            this.references = JSON.parse(new URL(url).searchParams.get('points'));fixture.sockets.push(this);
            queueMicrotask(() => this.update(12.25));
          }
          addEventListener(name, handler) {(this.handlers[name] ||= []).push(handler);}
          emit(name, event) {for (const handler of this.handlers[name] || []) handler(event);}
          update(value) {if (!this.closed) this.emit('message', {data: JSON.stringify({schemaVersion: 1, messageType: 'PointStates', states: fixture.states(this.references, value)})});}
          close(code = 1000) {if (this.closed) return;this.closed = true;this.emit('close', {code});}
        };
        fixture.visibility = hidden => {
          Object.defineProperty(document, 'hidden', {configurable: true, value: hidden});
          Object.defineProperty(document, 'visibilityState', {configurable: true, value: hidden ? 'hidden' : 'visible'});
          document.dispatchEvent(new Event('visibilitychange'));
          window.dispatchEvent(new Event(hidden ? 'blur' : 'focus'));
        };
      }, {channelKey});
      await page.route('**/api/**', async route => {
        const url = new URL(route.request().url()), p = url.pathname, fields = url.searchParams;
        requests.push(p + '?' + fields);
        assert.equal(route.request().method(), 'GET', 'the fixture must only read');
        const json = body => route.fulfill({json: body});
        if (p === '/api/v1/web/host') return json({schemaVersion: '1', webContractVersion: '1', hostKind: 'scada', authKind: 'sessionCookie'});
        if (p === '/api/v1/web/business') return json({schemaVersion: '1', state: 'fixed', business, version: '1', writable: false, runtimeReady: true});
        if (p === '/api/v1/auth/me') return json({schemaVersion: '1', user: {userId: 'user', username: 'admin'}, csrfToken: 'csrf', authzVersion});
        if (p === '/api/v1/web/context') return json({schemaVersion: '1', hostKind: 'scada', configAuthority: 'scadaProject', business, authzVersion, modules: ['monitoring'], workspaces: [{id: 'ops', name: '运行监控', entryPath: '/ops'}]});
        if (denied && ['/api/v1/runtime/catalog/projects', '/api/v1/runtime/catalog/channels', '/api/v1/runtime/catalog/points', '/api/v1/realtime/points/set'].includes(p))
          return route.fulfill({status: 403, json: {code: 'POINT_ACCESS_DENIED', message: '当前点位权限已撤销'}});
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
      await page.getByText('第 1 页 / 共 3 页 · 225 点', {exact: true}).waitFor();
      await page.getByRole('button', {name: '下一页', exact: true}).click();
      await page.getByRole('row', {name: '点100，当前有效', exact: true}).waitFor();
      await page.getByLabel('搜索点名', {exact: true}).fill('点');
      await page.clock.runFor(350);
      await page.getByText('第 1 页 / 共 3 页 · 225 点', {exact: true}).waitFor();
      await page.getByRole('button', {name: '下一页', exact: true}).click();
      await page.getByRole('row', {name: '点100，当前有效', exact: true}).waitFor();
      await page.getByRole('button', {name: '点100', exact: true}).click();
      await page.getByRole('region', {name: '点位详情', exact: true}).waitFor();
      const viewport = page.locator('.pc-central-point-table');
      await viewport.evaluate(element => {element.scrollTop = 200;});
      await page.getByRole('region', {name: '点位详情', exact: true}).getByText('12.25', {exact: true}).waitFor();
      const scrollTop = await viewport.evaluate(element => element.scrollTop);
      assert.ok(scrollTop > 0);
      const countCatalog = () => requests.filter(r => /runtime\/catalog|realtime\/points\/set/.test(r)).length;
      const countAncillary = () => requests.filter(r => /forwarding\/runtime|engineering\/published\/page/.test(r)).length;
      const before = {reads: countCatalog(), ancillary: countAncillary(), sockets: await page.evaluate(() => window.fixture.sockets.length)};
      await page.evaluate(() => {window.fixture.visibility(true);window.fixture.sockets.at(-1).update(23.75);});
      await page.clock.fastForward(31000);
      assert.equal(countCatalog(), before.reads, 'hidden timer ticks must not reread directories');
      assert.equal(countAncillary(), before.ancillary, 'hidden timer ticks must not reread runtime status or input settings');
      await page.evaluate(() => window.fixture.visibility(false));
      await page.getByText('第 2 页 / 共 3 页 · 225 点', {exact: true}).waitFor();
      assert.equal(await page.getByLabel('搜索点名', {exact: true}).inputValue(), '点');
      assert.equal(await viewport.evaluate(element => element.scrollTop), scrollTop, 'window switching preserves the scroll position');
      assert.equal(await page.getByRole('region', {name: '点位详情', exact: true}).isVisible(), true);
      await page.getByRole('region', {name: '点位详情', exact: true}).getByText('23.75', {exact: true}).waitFor();
      assert.equal(countCatalog(), before.reads, 'focus must preserve the existing directory');
      assert.equal(await page.evaluate(() => window.fixture.sockets.length), before.sockets, 'focus must preserve the existing subscription');
      assert.equal(await page.evaluate(() => window.fixture.sockets.at(-1).closed), false);
      await page.getByLabel('关闭点位详情', {exact: true}).click();
      await page.clock.fastForward(11000);
      assert.equal(countCatalog(), before.reads, 'no 10 second catalog polling');
      await page.clock.fastForward(120000);
      await page.waitForFunction(() => document.querySelector('tbody')?.innerText.includes('23.75'));
      assert.equal(countCatalog(), before.reads, 'foreground time must not trigger automatic directory reads');
      assert.equal(await page.evaluate(() => window.fixture.sockets.length), before.sockets, 'manual directories keep the live socket');
      await page.evaluate(() => window.fixture.sockets.at(-1).close());
      await page.getByRole('row', {name: '点100，待同步', exact: true}).waitFor();
      await page.clock.runFor(1000);
      await page.getByRole('row', {name: '点100，当前有效', exact: true}).waitFor();
      assert.equal(await page.evaluate(() => window.fixture.sockets.length), before.sockets + 1, 'real disconnect still resynchronizes');
      await page.evaluate(() => window.fixture.setActive(false));
      await page.waitForFunction(() => window.fixture.sockets.every(socket => socket.closed));
      await page.evaluate(() => window.fixture.setActive(true));
      await page.getByRole('row', {name: '点100，当前有效', exact: true}).waitFor();
      const mark = countCatalog();
      await page.getByRole('button', {name: '刷新', exact: true}).click();
      await page.getByRole('row', {name: '点0，当前有效', exact: true}).waitFor();
      assert.ok(countCatalog() > mark, 'manual synchronization still reads current authority and metadata');
      denied = true;authzVersion = '2';
      await page.evaluate(() => {window.fixture.visibility(true);window.fixture.sockets.at(-1).close(1008);});
      await page.waitForFunction(() => !document.body.innerText.includes('12.25') && !document.body.innerText.includes('23.75'));
      await page.evaluate(() => window.fixture.visibility(false));
      await page.getByRole('alert').first().waitFor();
      assert.equal(await page.getByRole('button', {name: '点0', exact: true}).count(), 0, 'revocation removes old point rows even while hidden');
      assert.deepEqual(errors, []);
      console.log(`PASS ${business}: focus/visibility retain page, filter, details and socket; no periodic catalog reads; refresh button, live values, disconnect, route hide and revocation`);
      await page.close();
    }
  } finally {
    await browser?.close();
    if (server?.listening) await new Promise(resolve => server.close(resolve));
    fs.rmSync(dir, {recursive: true, force: true});
  }
})().catch(error => {console.error(error);process.exitCode = 1;});
