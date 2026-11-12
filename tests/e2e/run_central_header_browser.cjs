#!/usr/bin/env node
// Real unified host plus read-only fixture APIs: portal lifecycle and layout.
const assert=require('node:assert/strict');
const fs=require('node:fs'),path=require('node:path'),http=require('node:http');
const {chromium}=require('playwright');
const directory=path.resolve(process.argv[2]||path.join(__dirname,'../../web/dist'),'scada');
const manifest=JSON.parse(fs.readFileSync(path.join(directory,'web-build.json')));
const assets=new Map(manifest.assets.map(asset=>[asset.url,asset]));
const server=http.createServer((req,res)=>{const pathname=new URL(req.url,'http://localhost').pathname,filename=manifest.documentRoutes.includes(pathname)?'/index.html':pathname,asset=assets.get(filename);if(!asset)return res.writeHead(404).end();res.writeHead(200,{'content-type':asset.mimeType}).end(fs.readFileSync(path.join(directory,filename)));});
(async()=>{
 await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
 const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
 try{
  const page=await browser.newPage({viewport:{width:1440,height:900}}),errors=[],writes=[];
  let publicationUnavailable=false;
  page.on('pageerror',error=>errors.push(error.message));
  await page.route('**/api/**',async route=>{
   const req=route.request(),pathname=new URL(req.url()).pathname;if(req.method()!=='GET')writes.push(pathname);
   let status=200,body;
   if(pathname==='/api/v1/web/host')body={schemaVersion:'1',webContractVersion:'1',hostKind:'scada',authKind:'sessionCookie'};
   else if(pathname==='/api/v1/web/business')body={schemaVersion:'1',state:'fixed',business:'central',writable:false};
   else if(pathname==='/api/v1/auth/me')body={schemaVersion:'1',user:{userId:'fixture',username:'fixture',displayName:'界面测试'},csrfToken:'fixture',authzVersion:'1'};
   else if(pathname==='/api/v1/web/context')body={schemaVersion:'1',hostKind:'scada',configAuthority:'scadaProject',authzVersion:'1',modules:manifest.modules,workspaces:['ops','engineering','diagnostics'].map(id=>({id,name:id,entryPath:`/${id}`}))};
   else if(pathname==='/api/v1/projects')body={schemaVersion:'1',projects:[{projectId:'fixture-project',name:'顶栏集成测试工程',status:'pending_activation',activeRevisionId:null,rowVersion:'1'}],nextAfterProjectId:null};
   else if(pathname==='/api/v1/publication-tasks'){status=publicationUnavailable?503:404;body=publicationUnavailable?{message:'原任务暂不可读取'}:{code:'PUBLICATION_TASK_NOT_FOUND',message:'没有发布任务'};}
   else if(pathname==='/api/v1/draft-revisions/list')body={schemaVersion:'1',projectId:'fixture-project',activeRevisionId:null,projectRowVersion:'1',drafts:[],nextBeforeRevisionNumber:null};
   else{status=404;body={message:'隔离夹具没有此接口'};}
   await route.fulfill({status,contentType:'application/json',body:JSON.stringify(body)});
  });
  await page.goto(`http://127.0.0.1:${server.address().port}/engineering`);
  const slot=page.locator('#central-project-header-slot');
  await slot.getByText('顶栏集成测试工程').waitFor();
  const save=slot.getByRole('button',{name:'保存草稿'}),publish=slot.getByRole('button',{name:'检查与发布'});
  assert.equal(await save.isVisible(),true);assert.equal(await publish.isVisible(),true);
  assert.equal(await save.isDisabled(),true);assert.equal(await publish.isDisabled(),true);
  assert.equal(await page.locator('.project-setup .ps-heading-actions').count(),0,'portal content occurs only in the top bar');
  await page.setViewportSize({width:390,height:844});
  assert.equal(await save.isVisible(),true);assert.equal(await publish.isVisible(),true);
  assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1),'390px viewport must not overflow');
  for(const control of [save,publish]){const box=await control.boundingBox();assert.ok(box&&box.x>=0&&box.x+box.width<=390,'top-bar action must be fully visible');}
  await page.setViewportSize({width:1440,height:900});
  await page.locator('.ps-central-empty').getByRole('button',{name:'添加采集通道'}).click({timeout:3000});
  const address=page.locator('.ps-source').first().getByLabel('采集通道装置 IP 地址');await address.fill('192.0.2.18');
  await page.locator('#ops-tab-realtime').click();
  assert.equal(new URL(page.url()).pathname,'/engineering','unsaved channel edits keep the current workspace');
  assert.equal(await address.inputValue(),'192.0.2.18');assert.equal(await save.isVisible(),true);
  assert.equal(await save.isDisabled(),true,'missing point table keeps the action disabled');assert.deepEqual(writes,[]);
  // Discard fixture-only local state by reloading; verify clean route transitions.
  await page.reload();await slot.getByText('顶栏集成测试工程').waitFor();
  await page.locator('#ops-tab-realtime').click();await page.waitForURL(url=>url.pathname==='/ops');
  await page.waitForFunction(()=>!document.querySelector('#central-project-header-slot .central-project-meta'));
  assert.equal(await slot.locator('button').count(),0,'runtime must not retain engineering portal controls');
  await page.locator('#engineering-nav-setup').click();await page.waitForURL(url=>url.pathname==='/engineering');
  await slot.getByText('顶栏集成测试工程').waitFor();assert.equal(await slot.locator('.central-project-meta').count(),1);
  publicationUnavailable=true;await page.reload();await page.getByText('原发布任务状态').waitFor();
  assert.equal(await slot.getByRole('button',{name:'保存草稿'}).isDisabled(),true);
  assert.equal(await slot.getByRole('button',{name:'检查与发布'}).isDisabled(),true);
  assert.equal(await page.locator('.ps-central-empty').getByRole('button',{name:'添加采集通道'}).isDisabled(),true,'unresolved publication recovery must keep editing locked');
  assert.deepEqual(errors,[]);assert.deepEqual(writes,[]);
  console.log('PASS central header portal: real controls, blocked dirty navigation, clean route lifecycle and 390px layout');
 }finally{await browser.close();server.close();}
})().catch(error=>{console.error(error);server.close();process.exitCode=1;});
