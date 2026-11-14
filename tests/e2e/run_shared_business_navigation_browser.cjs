#!/usr/bin/env node
// Production bundle; every API call is intercepted, and mutations are rejected.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),http=require('node:http');
const {chromium}=require('playwright');
const directory=path.resolve(__dirname,'../../web/dist/scada');
const manifest=JSON.parse(fs.readFileSync(path.join(directory,'web-build.json'))),assets=new Map(manifest.assets.map(asset=>[asset.url,asset]));
(async()=>{
 const server=http.createServer((req,res)=>{const url=new URL(req.url,'http://localhost'),name=manifest.documentRoutes.includes(url.pathname)?'/index.html':url.pathname,asset=assets.get(name);if(!asset)return res.writeHead(404).end();res.writeHead(200,{'content-type':asset.mimeType}).end(fs.readFileSync(path.join(directory,name)));});
 let browser;
 try{
  await new Promise((resolve,reject)=>server.once('error',reject).listen(0,'127.0.0.1',resolve));
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  for(const business of ['forward','auxiliary','central'])for(const identity of [true,false]){
   const page=await browser.newPage({viewport:{width:1366,height:768}}),errors=[],writes=[];
   page.setDefaultTimeout(10000);page.on('pageerror',error=>errors.push(error.message));
   await page.route('**/api/**',async route=>{
    const request=route.request(),pathname=new URL(request.url()).pathname;
    if(request.method()!=='GET'){writes.push(pathname);return route.fulfill({status:403,json:{message:'隔离夹具不允许写入'}});}
    let body,status=200;
    if(pathname==='/api/v1/web/host')body={schemaVersion:'1',webContractVersion:'1',hostKind:'scada',authKind:'sessionCookie'};
    else if(pathname==='/api/v1/web/business')body={schemaVersion:'1',state:'fixed',business,writable:false};
    else if(pathname==='/api/v1/auth/me')body={schemaVersion:'1',user:{userId:'fixture',username:'fixture',displayName:'夹具用户'},csrfToken:'fixture',authzVersion:'1'};
    else if(pathname==='/api/v1/web/context')body={schemaVersion:'1',hostKind:'scada',configAuthority:'scadaProject',authzVersion:'1',modules:identity?manifest.modules:manifest.modules.filter(id=>!['identity','pointDiagnostics'].includes(id)),workspaces:['ops','engineering','diagnostics'].map(id=>({id,name:id,entryPath:`/${id}`}))};
    else if(pathname==='/api/v1/projects')body={schemaVersion:'1',projects:[],nextAfterProjectId:null};
    else {status=404;body={message:'夹具不提供此接口'};}
    await route.fulfill({status,json:body});
   });
   await page.goto(`http://127.0.0.1:${server.address().port}/engineering`);
   await page.locator('#engineering-nav-setup').waitFor({state:'visible'});
   assert.equal(await page.locator('#engineering-nav-setup span').innerText(),'采集配置');
   assert.equal(await page.locator('#engineering-nav-forwarding').isVisible(),true);
   assert.equal(await page.locator('.pc-maintenance-tabs[aria-label="配置与维护"]').count(),0);
   if(identity){
    const maintenance=page.getByRole('region',{name:'系统维护',exact:true});
    await maintenance.getByRole('button',{name:'用户与权限'}).waitFor();
    await page.locator('#ops-tab-realtime').click();await page.waitForURL(url=>url.pathname==='/ops');
    await maintenance.getByRole('button',{name:'用户与权限'}).click();await page.waitForURL(url=>url.pathname==='/engineering');
    assert.equal(await page.locator('#engineering-nav-users').getAttribute('aria-current'),'page');
    await maintenance.getByRole('link',{name:'日志与诊断'}).click();await page.waitForURL(url=>url.pathname==='/diagnostics');
    assert.equal(await maintenance.locator('[aria-current=page]').count(),1,'only the current system-maintenance entry is selected');await page.getByRole('tab',{name:'点位诊断',exact:true}).waitFor();await page.getByRole('tab',{name:'操作与事件',exact:true}).click();assert.equal(await page.getByRole('tab',{name:'操作与事件',exact:true}).getAttribute('aria-selected'),'true');
    if(process.env.SHARED_UI_CAPTURE_DIR){fs.mkdirSync(process.env.SHARED_UI_CAPTURE_DIR,{recursive:true});await page.screenshot({path:path.join(process.env.SHARED_UI_CAPTURE_DIR,`${business}-maintenance-1366.png`),fullPage:true});}
    await page.setViewportSize({width:390,height:844});await page.getByRole('button',{name:'打开导航',exact:true}).click();assert.equal(await maintenance.isVisible(),true);await page.keyboard.press('Escape');assert.equal(await page.getByRole('button',{name:'打开导航',exact:true}).getAttribute('aria-expanded'),'false');
   }else{
    assert.equal(await page.locator('#central-maintenance-users-slot').count(),0);assert.equal(await page.getByRole('link',{name:'日志与诊断'}).count(),0);
   }
   assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),'page fits viewport');assert.deepEqual(errors,[]);assert.deepEqual(writes,[]);await page.close();
   console.log(`PASS ${business} shared maintenance navigation, identity=${identity}`);
  }
 }finally{await browser?.close();if(server.listening)await new Promise(resolve=>server.close(resolve));}
})().catch(error=>{console.error(error);process.exitCode=1;});
