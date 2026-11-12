#!/usr/bin/env node
// Production bundle, controlled API only: project picker, alarm states and revoked access.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),http=require('node:http');
const {chromium}=require('playwright');
const directory=path.resolve(process.argv[2]||'web/dist','scada'),manifest=JSON.parse(fs.readFileSync(path.join(directory,'web-build.json'))),assets=new Map(manifest.assets.map(a=>[a.url,a]));
const server=http.createServer((req,res)=>{const pathname=new URL(req.url,'http://localhost').pathname,key=manifest.documentRoutes.includes(pathname)?'/index.html':pathname,asset=assets.get(key);if(!asset)return res.writeHead(404).end();res.writeHead(200,{'content-type':asset.mimeType}).end(fs.readFileSync(path.join(directory,key)));});
(async()=>{await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));const browser=await chromium.launch({headless:true,executablePath:'/usr/bin/google-chrome'});try{
 const page=await browser.newPage({viewport:{width:1265,height:712}}),errors=[];let denied=false,projectsAvailable=false;
 page.on('pageerror',error=>errors.push(error.message));
 await page.route('**/api/**',async route=>{const req=route.request(),url=new URL(req.url()),p=url.pathname;let status=200,body;
 if(p==='/api/v1/web/host')body={schemaVersion:'1',webContractVersion:'1',hostKind:'scada',authKind:'sessionCookie'};
 else if(p==='/api/v1/web/business')body={schemaVersion:'1',state:'fixed',business:'central',writable:false};
 else if(p==='/api/v1/auth/me')body={schemaVersion:'1',user:{userId:'fixture',username:'fixture',displayName:'告警核验'},csrfToken:'fixture',authzVersion:'1'};
 else if(p==='/api/v1/web/context')body={schemaVersion:'1',hostKind:'scada',configAuthority:'scadaProject',authzVersion:'1',modules:['monitoring','alarms'],workspaces:[{id:'ops',name:'工作区',entryPath:'/ops'}]};
 else if(p==='/api/v1/runtime/catalog/projects')body={schemaVersion:1,purpose:'realtime',projects:projectsAvailable?[{projectId:'p',name:'测试工程',status:'active',activeRevisionId:'r'}]:[],nextAfterProjectId:null};
 else if(p==='/api/v1/alarms/states'){if(denied){status=403;body={message:'测试权限已撤销'};}else body={schemaVersion:1,projectId:'p',configRevision:'r',states:[]};}
 else {status=404;body={message:'独立夹具未提供此接口'};}
 await route.fulfill({status,contentType:'application/json',body:JSON.stringify(body)});});
 await page.goto(`http://127.0.0.1:${server.address().port}/ops`);await page.waitForResponse(response=>response.url().includes('/runtime/catalog/projects'));projectsAvailable=true;await page.locator('#ops-tab-alarms').click();const root=page.getByRole('region',{name:'告警监视'});
 await root.getByRole('heading',{name:'选择工程后查看告警'}).waitFor();assert.equal(await root.locator('#alarm-current-state-rows').count(),0);
 await root.locator('details').filter({has:page.getByText('选择工程',{exact:true})}).first().locator('summary').click();await root.getByLabel('选择工程').selectOption('p');await root.getByRole('button',{name:'查询告警'}).click();
 await root.getByLabel('告警总览').waitFor();assert.equal(await root.locator('.alarm-summary > div').count(),6);await root.getByText('当前筛选范围内没有告警状态。').waitFor();
 denied=true;await root.locator('summary').filter({hasText:'切换工程'}).click();await root.getByRole('button',{name:'刷新状态'}).click();await root.getByText('测试权限已撤销').waitFor();assert.equal(await root.locator('.alarm-summary').count(),0);assert.deepEqual(errors,[]);
 console.log('PASS central alarm: authorized project catalog, confirmed empty states, and revoked-access clearing');
 }finally{await browser.close();server.close();}})().catch(error=>{console.error(error);server.close();process.exitCode=1;});
