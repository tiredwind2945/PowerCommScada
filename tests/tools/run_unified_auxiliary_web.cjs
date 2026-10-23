#!/usr/bin/env node
// Real auxiliary business surface inside the unified production shell.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const {chromium}=require(require.resolve('playwright',{paths:[path.resolve(__dirname,'../e2e')]}));
(async()=>{
  const state=path.resolve(process.argv[2]), artifacts=path.resolve(process.argv[3]);
  const access=JSON.parse(fs.readFileSync(path.join(state,'access.json'),'utf8'));
  const origin=new URL(access.url).origin;
  fs.mkdirSync(artifacts,{recursive:true,mode:0o700});
  const browser=await chromium.launch({headless:true,executablePath:'/usr/bin/google-chrome'});
  const errors=[],failedAssets=[],requests=[];
  try{
    const page=await browser.newPage();
    page.on('pageerror',error=>errors.push(error.message));
    page.on('request',request=>{const url=new URL(request.url());if(url.pathname.startsWith('/api/'))requests.push(url.origin+url.pathname);});
    page.on('response',response=>{if(new URL(response.url()).pathname.startsWith('/assets/')&&response.status()!==200)failedAssets.push(new URL(response.url()).pathname);});
    await page.goto(origin+'/ops');
    await page.locator('#username').fill(access.username);
    await page.locator('#password').fill(access.password);
    await page.locator('#login-button').click();
    await page.waitForURL(url=>url.pathname==='/workspaces');
    assert.equal(await page.locator('#workspace-list .workspace-card').count(),3);
    await page.locator('#workspace-list a[href="/ops"]').click();
    const surface=page.locator('.aux-prototype-host[data-shell-embedded="true"]');
    await surface.locator('.aux-native .main').waitFor({state:'visible',timeout:30000});
    await surface.locator('.bottom-note').waitFor({state:'attached'});
    assert.match(await surface.locator('.bottom-note').textContent(),/已发布修订/);
    await page.waitForFunction(()=>{const shadow=document.querySelector('.aux-prototype-host[data-shell-embedded="true"]')?.shadowRoot;const label=shadow?.querySelector('.health-ring')?.getAttribute('aria-label')||'';return /^数据可用率 [1-9][0-9]*%$/.test(label);},{},{timeout:30000});
    await surface.getByText('正在核验告警权限…',{exact:true}).waitFor({state:'hidden'});
    assert.equal(await page.locator('.pc-brand-bar').count(),1);
    assert.equal(await surface.locator('.topbar .brand,.topbar .workspace,.topbar .top-user').count(),0);
    assert.equal(await surface.locator('[data-action="appearance"]').count(),1);
    assert.equal(await surface.locator('[data-action="enter-presentation"]').count(),1);
    const header=await page.locator('.pc-brand-bar').boundingBox(),body=await surface.boundingBox();
    assert.ok(body.y>=header.y+header.height-1,'business surface must not cover the common account header');
    await page.screenshot({path:path.join(artifacts,'auxiliary-shared-shell.png'),fullPage:true});
    await page.locator('.pc-app-navigation a[href="/engineering"]').click();
    await page.locator('#engineering-panel').waitFor({state:'visible'});
    await page.locator('.pc-app-navigation a[href="/ops"]').click();
    await surface.locator('.aux-native .main').waitFor({state:'visible'});
    await page.reload();
    await page.waitForURL(url=>url.pathname==='/workspaces');
    await page.locator('#workspace-list a[href="/ops"]').click();
    await surface.locator('.aux-native .main').waitFor({state:'visible'});
    const response=await page.evaluate(async()=>{const response=await fetch('/api/v1/web/context',{credentials:'same-origin'});return {status:response.status,body:await response.json()};});
    assert.equal(response.status,200);
    const context=response.body;
    assert.equal(context.hostKind,'scada');
    assert.ok(context.modules.includes('equipment'));
    assert.ok(requests.every(url=>new URL(url).origin===origin));
    assert.ok(!requests.some(url=>new URL(url).pathname.startsWith('/api/v1/config')));
    assert.deepEqual(failedAssets,[]);assert.deepEqual(errors,[]);
    await page.locator('#logout-button').click();await page.waitForURL(url=>url.pathname==='/login');
    fs.writeFileSync(path.join(artifacts,'report.json'),JSON.stringify({passed:true,purpose:'real-auxiliary-unified-shell',checks:['three-workspace-entry','published-fixed-business-view','confirmed-live-business-data','single-account-header','appearance-and-fullscreen-tools','business-does-not-cover-shell','engineering-return','reload-selects-again','same-origin-central-api','no-resource-or-browser-errors','logout'],schemaVersion:1},null,2),{mode:0o600});
    console.log('PASS: real auxiliary fixed pages, common shell, engineering return, reload and logout');
  }finally{await browser.close();}
})().catch(error=>{console.error(error.message);process.exitCode=1;});
