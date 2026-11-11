#!/usr/bin/env node
// Production SCADA bundle with isolated HTTP fixtures; no live deployment or devices.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const http = require('node:http');
const {chromium} = require('playwright');
const directory = path.resolve(process.argv[2] || path.join(__dirname, '../../web/dist'), 'scada');
const manifest = JSON.parse(fs.readFileSync(path.join(directory, 'web-build.json')));
const assets = new Map(manifest.assets.map(asset => [asset.url, asset]));
const server = http.createServer((req, res) => {
  const pathname = new URL(req.url, 'http://localhost').pathname;
  const filename = manifest.documentRoutes.includes(pathname) ? '/index.html' : pathname;
  const asset = assets.get(filename);
  if (!asset) {res.writeHead(404).end();return;}
  res.writeHead(200, {'content-type':asset.mimeType}).end(fs.readFileSync(path.join(directory, filename)));
});
(async () => {
  await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
  const browser = await chromium.launch({headless:true, executablePath:process.env.CHROME_PATH || '/usr/bin/google-chrome'});
  try {
    for (const configuration of [true, false]) {
      const page = await browser.newPage();
      const errors = [], calls = [];
      page.on('pageerror', error => errors.push(error.message));
      await page.route('**/api/**', async route => {
        const req = route.request(), pathname = new URL(req.url()).pathname;
        calls.push({pathname, method:req.method()});
        let status = 200, body;
        if (pathname === '/api/v1/web/host') body = {schemaVersion:'1',webContractVersion:'1',hostKind:'scada',authKind:'sessionCookie'};
        else if (pathname === '/api/v1/web/business') body = {schemaVersion:'1',state:'fixed',business:'central',writable:false};
        else if (pathname === '/api/v1/auth/me') body = {schemaVersion:'1',user:{userId:'fixture',username:'fixture',displayName:'夹具用户'},csrfToken:'fixture',authzVersion:'1'};
        else if (pathname === '/api/v1/web/context') body = {schemaVersion:'1',hostKind:'scada',configAuthority:'scadaProject',authzVersion:'1',modules:configuration?manifest.modules:manifest.modules.filter(id=>id!=='configuration'),workspaces:['ops','engineering','diagnostics'].map(id=>({id,name:id,entryPath:`/${id}`}))};
        else if (pathname === '/api/v1/projects') body = {schemaVersion:'1',projects:[],nextAfterProjectId:null};
        else {status = 404;body = {message:'夹具不提供此接口'};}
        await route.fulfill({status,contentType:'application/json',body:JSON.stringify(body)});
      });
      await page.goto(`http://127.0.0.1:${server.address().port}/login`);
      if (configuration) {
        await page.locator('#engineering-setup-root').waitFor({state:'visible'});
        assert.equal(new URL(page.url()).pathname, '/engineering');
        assert.equal(await page.locator('.pc-business-fixed').innerText(), '集控系统');
        assert.equal(await page.locator('.pc-business-selector').count(), 0);
      } else {
        await page.locator('#workspace-list').waitFor({state:'visible'});
        assert.equal(new URL(page.url()).pathname, '/workspaces');
        assert.equal(await page.locator('#engineering-panel:visible').count(), 0);
        assert.equal(await page.getByRole('button', {name:/快捷配置工程/}).count(), 0);
        assert.equal(calls.some(call => call.pathname === '/api/v1/projects'), false);
      }
      assert.deepEqual(errors, []);
      assert.equal(calls.some(call => call.method !== 'GET'), false);
      await page.close();
    }
    // Exercise the actual SCADA controller and sidebar with both full and reduced
    // capability sets. API fixtures intentionally contain no project data.
    for (const modules of [manifest.modules, ['monitoring','equipment']]) {
      const page = await browser.newPage({viewport:{width:1440,height:900}});
      const errors = [];
      page.on('pageerror', error => errors.push(error.message));
      await page.route('**/api/**', async route => {
        const pathname = new URL(route.request().url()).pathname;
        let status = 200, body;
        if (pathname === '/api/v1/web/host') body = {schemaVersion:'1',webContractVersion:'1',hostKind:'scada',authKind:'sessionCookie'};
        else if (pathname === '/api/v1/web/business') body = {schemaVersion:'1',state:'fixed',business:'central',writable:false};
        else if (pathname === '/api/v1/auth/me') body = {schemaVersion:'1',user:{userId:'fixture',username:'fixture',displayName:'夹具用户'},csrfToken:'fixture',authzVersion:'1'};
        else if (pathname === '/api/v1/web/context') body = {schemaVersion:'1',hostKind:'scada',configAuthority:'scadaProject',authzVersion:'1',modules,workspaces:['ops','engineering','diagnostics'].map(id=>({id,name:id,entryPath:`/${id}`}))};
        else if (pathname === '/api/v1/projects') body = {schemaVersion:'1',projects:[],nextAfterProjectId:null};
        else {status = 404; body = {message:'夹具不提供此接口'};}
        await route.fulfill({status,contentType:'application/json',body:JSON.stringify(body)});
      });
      await page.goto(`http://127.0.0.1:${server.address().port}/ops`);
      await Promise.race([page.locator('#workspace-list').waitFor({state:'visible'}), page.locator('#central-runtime-navigation .ops-tabs').waitFor({state:'visible'})]);
      if (await page.locator('#workspace-list').isVisible()) await page.locator('#workspace-list a[href="/ops"]').click();
      const nav = page.locator('#central-runtime-navigation');
      await nav.waitFor({state:'visible'});
      if (new URL(page.url()).pathname !== '/ops') await page.locator('.pc-app-navigation a[href="/ops"]').click();
      await page.waitForURL(url=>url.pathname==='/ops');
      const full = modules.includes('screens');
      const expected = full ? ['screen','realtime','history','alarms','control','equipment','reports'] : ['realtime','equipment','reports'];
      assert.deepEqual(await nav.locator('button:visible').evaluateAll(nodes=>nodes.map(node=>node.id.replace('ops-tab-',''))), expected);
      assert.equal(await page.locator('#ops-panel .ops-tabs').count(), 0);
      assert.equal(await page.locator(`#ops-tab-${full?'screen':'realtime'}`).getAttribute('aria-selected'), 'true');
      for (const view of expected) {
        await page.locator(`#ops-tab-${view}`).click();
        assert.equal(await page.locator(`#ops-tab-${view}`).getAttribute('aria-selected'), 'true');
        assert.equal(await nav.locator('[aria-selected="true"]').count(), 1);
      }
      // The parent returns to the default available view after visiting another.
      await page.locator('.pc-app-navigation a[href="/ops"]').click();
      assert.equal(await page.locator(`#ops-tab-${full?'screen':'realtime'}`).getAttribute('aria-selected'), 'true');
      await page.setViewportSize({width:390,height:844});
      for (const view of expected) {
        await page.locator(`#ops-tab-${view}`).click();
        assert.equal(await page.locator(`#ops-tab-${view}`).getAttribute('aria-selected'), 'true');
        assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth), `${view} must fit 390px viewport`);
      }
      assert.deepEqual(errors, []);
      await page.close();
    }
    console.log('集控入口浏览器夹具通过：有配置权限进入工程；缺配置权限不自动进入或读取工程。');
  } finally {await browser.close();server.close();}
})().catch(error => {console.error(error);server.close();process.exitCode=1;});
