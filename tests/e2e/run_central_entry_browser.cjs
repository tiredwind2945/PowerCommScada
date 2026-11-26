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
const captureDir = process.env.CENTRAL_UI_CAPTURE_DIR;
if (captureDir) fs.mkdirSync(captureDir, {recursive:true});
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
      await Promise.race([page.locator('#workspace-list').waitFor({state:'visible'}), page.locator('#realtime-navigation-group #ops-tab-realtime').waitFor({state:'visible'})]);
      if (await page.locator('#workspace-list').isVisible()) await page.locator('#workspace-list a[href="/ops"]').click();
      const nav = page.locator('#central-runtime-navigation');
      await nav.waitFor({state:'visible'});
      assert.equal(await page.locator('#realtime-navigation-group #ops-tab-realtime').count(),1);
      assert.equal(await page.locator('#realtime-navigation-group #forward-runtime-navigation').count(),1);
      assert.equal(await page.locator('#realtime-navigation-group #ops-tab-alarms').count(),0);
      assert.equal(await page.locator('#realtime-navigation-group').evaluate(node=>node.nextElementSibling?.classList.contains('ops-tabs')),true);
      if (new URL(page.url()).pathname !== '/ops') await page.locator('#ops-tab-realtime').click();
      await page.waitForURL(url=>url.pathname==='/ops');
      const full = modules.includes('screens');
      const expected = full ? ['realtime','screen','history','reports','alarms','control','equipment'] : ['realtime','reports','equipment'];
      assert.deepEqual(await nav.locator('button:visible').evaluateAll(nodes=>nodes.map(node=>node.id.replace('ops-tab-',''))), expected.filter(view=>!['control','equipment'].includes(view)));
      await page.locator('#central-extra-navigation .central-more-runtime > summary').click();
      assert.deepEqual(await page.locator('#central-runtime-navigation button:visible, #central-extra-navigation .central-more-runtime button:visible').evaluateAll(nodes=>nodes.map(node=>node.id.replace('ops-tab-',''))), expected);
      for (const view of Object.keys({realtime:1,screen:1,history:1,reports:1,alarms:1,control:1,equipment:1}).filter(view => !expected.includes(view))) {
        assert.equal(await page.locator(`#ops-tab-${view}`).isVisible(), false, `${view} without capability must remain hidden`);
        assert.equal(await page.locator(`#ops-tab-${view}`).evaluate(node => node.getClientRects().length), 0);
        assert.equal(await page.locator(`#ops-tab-${view}`).evaluate(node => {node.focus();return document.activeElement===node;}), false, `${view} without capability must not receive keyboard focus`);
      }
      assert.equal(await page.locator('#ops-panel .ops-tabs').count(), 0);
      assert.equal(await page.locator('#ops-tab-realtime').getAttribute('aria-selected'), 'true');
      for (const view of expected) {
        await page.locator(`#ops-tab-${view}`).click();
        assert.equal(await page.locator(`#ops-tab-${view}`).getAttribute('aria-selected'), 'true');
        assert.equal(await page.locator('.pc-app-navigation [aria-selected="true"]').count(), 1);
        if (captureDir && full) await page.screenshot({path:path.join(captureDir, `runtime-${view}-1440.png`),fullPage:true});
      }
      // Keyboard movement follows the visible central order.
      await page.locator('#ops-tab-realtime').focus();
      await page.keyboard.press('ArrowDown');
      assert.equal(await page.locator(`#ops-tab-${expected[1]}`).getAttribute('aria-selected'), 'true');
      await page.keyboard.press('End');
      assert.equal(await page.locator(`#ops-tab-${expected.at(-1)}`).getAttribute('aria-selected'), 'true');
      await page.keyboard.press('Home');
      assert.equal(await page.locator('#ops-tab-realtime').getAttribute('aria-selected'), 'true');
      assert.equal(await page.locator('.pc-navigation-group[aria-label="运行监控"]').count(), 1);
      assert.equal(await page.locator('.pc-app-navigation a[href="/ops"]').count(), 0);
      if (full) {
        assert.equal(await page.locator('.pc-app-navigation').getByText('配置与维护', {exact:true}).count(), 0);
        assert.equal(await page.locator('.pc-maintenance-tabs').count(), 0);
        assert.equal(await page.locator('#scada-engineering-navigation-slot .engineering-sidebar').isVisible(), true);
        await page.locator('#engineering-nav-setup').click();
        await page.waitForURL(url=>url.pathname==='/engineering');
        assert.equal(await page.locator('#engineering-nav-setup').getAttribute('aria-current'), 'page');
        await page.getByRole('link',{name:'日志与事件'}).click();
        await page.waitForURL(url=>url.pathname==='/diagnostics');
        assert.equal(await page.getByRole('link',{name:'日志与事件'}).getAttribute('aria-current'), 'page');
        assert.equal(await page.locator('#diagnostics-panel').isVisible(), true);
        if (captureDir) await page.screenshot({path:path.join(captureDir, 'maintenance-logs-1440.png'),fullPage:true});
        await page.locator('#ops-tab-realtime').click();
        await page.waitForURL(url=>url.pathname==='/ops');
        await page.locator('#engineering-nav-users').click();
        await page.waitForURL(url=>url.pathname==='/engineering');
        assert.equal(await page.locator('#engineering-nav-users').getAttribute('aria-current'), 'page');
        await page.locator('#ops-tab-realtime').click();
        await page.waitForURL(url=>url.pathname==='/ops');
        await page.locator('#engineering-nav-screens').click();
        await page.waitForURL(url=>url.pathname==='/engineering');
        assert.equal(await page.locator('#engineering-nav-screens').getAttribute('aria-current'), 'page');
        if (captureDir) {
          for (const view of ['overview','setup','acquisition','forwarding','alarms','control','equipment','screens','publication','users']) {
            const item = page.locator(`#engineering-nav-${view}`);
            if (!await item.isVisible()) continue;
            await item.click();
            await page.screenshot({path:path.join(captureDir, `engineering-${view}-1440.png`),fullPage:true});
          }
        }
        await page.locator('#ops-tab-realtime').click();
        await page.waitForURL(url=>url.pathname==='/ops');
      }
      if (full) {
        await page.setViewportSize({width:1920,height:1080});
        for (const view of expected) {
          await page.locator(`#ops-tab-${view}`).click();
          const overflow = await page.evaluate(() => ({width:document.documentElement.scrollWidth,viewport:innerWidth}));
          assert.ok(overflow.width <= overflow.viewport, `${view} must fit 1920px viewport: ${JSON.stringify(overflow)}`);
          if (captureDir && ['realtime','reports'].includes(view)) await page.screenshot({path:path.join(captureDir, `runtime-${view}-1920.png`),fullPage:true});
        }
        await page.setViewportSize({width:683,height:384});
        const zoomReflow = await page.evaluate(() => ({width:document.documentElement.scrollWidth,viewport:innerWidth}));
        assert.ok(zoomReflow.width <= zoomReflow.viewport, `200% reflow width must fit: ${JSON.stringify(zoomReflow)}`);
      }
      await page.setViewportSize({width:390,height:844});
      await page.getByRole('button',{name:'打开导航'}).click();
      await page.locator('#ops-tab-realtime').focus();
      await page.keyboard.press('Escape');
      assert.equal(await page.getByRole('button',{name:'打开导航'}).getAttribute('aria-expanded'), 'false');
      assert.equal(await page.getByRole('button',{name:'打开导航'}).evaluate(node=>document.activeElement===node), true);
      for (const view of expected) {
        assert.equal(await page.locator('#workspace-navigation').isVisible(), false);
        await page.getByRole('button',{name:'打开导航'}).click();
        assert.equal(await page.locator('#workspace-navigation').isVisible(), true);
        await page.locator(`#ops-tab-${view}`).click();
        assert.equal(await page.locator(`#ops-tab-${view}`).getAttribute('aria-selected'), 'true');
        assert.equal(await page.getByRole('button',{name:'打开导航'}).getAttribute('aria-expanded'), 'false');
        const overflow = await page.evaluate(() => ({width:document.documentElement.scrollWidth, viewport:window.innerWidth, elements:[...document.querySelectorAll('body *')].filter(e=>e.getBoundingClientRect().right>window.innerWidth+1 && !e.closest('#central-runtime-navigation, .engineering-navigation')).slice(-20).map(e=>`${e.tagName}.${e.className}:${Math.round(e.getBoundingClientRect().right)}`)}));
        assert.ok(overflow.width <= overflow.viewport, `${view} must fit 390px viewport: ${JSON.stringify(overflow)}`);
        if (captureDir && full) await page.screenshot({path:path.join(captureDir, `runtime-${view}-390.png`),fullPage:true});
      }
      if (captureDir && full) {
        for (const view of ['overview','setup','acquisition','forwarding','alarms','control','equipment','screens','publication','users']) {
          await page.getByRole('button',{name:'打开导航'}).click();
          const item = page.locator(`#engineering-nav-${view}`);
          if (!await item.isVisible()) {await page.getByRole('button',{name:'关闭导航'}).click();continue;}
          await item.click();
          const overflow = await page.evaluate(() => ({width:document.documentElement.scrollWidth,viewport:innerWidth}));
          assert.ok(overflow.width <= overflow.viewport, `${view} must fit 390px viewport: ${JSON.stringify(overflow)}`);
          await page.screenshot({path:path.join(captureDir, `engineering-${view}-390.png`),fullPage:true});
        }
        await page.getByRole('button',{name:'打开导航'}).click();
        await page.getByRole('link',{name:'日志与事件'}).click();
        const maintenanceOverflow = await page.evaluate(() => ({width:document.documentElement.scrollWidth,viewport:innerWidth}));
        assert.ok(maintenanceOverflow.width <= maintenanceOverflow.viewport, `maintenance must fit 390px viewport: ${JSON.stringify(maintenanceOverflow)}`);
        await page.screenshot({path:path.join(captureDir, 'maintenance-logs-390.png'),fullPage:true});
      }
      assert.deepEqual(errors, []);
      await page.close();
    }
    console.log('集控入口浏览器夹具通过：有配置权限进入工程；缺配置权限不自动进入或读取工程。');
  } finally {await browser.close();server.close();}
})().catch(error => {console.error(error);server.close();process.exitCode=1;});
