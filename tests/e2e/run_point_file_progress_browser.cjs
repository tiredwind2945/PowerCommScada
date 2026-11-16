#!/usr/bin/env node
// Actual shared acquisition editor; all HTTP is intercepted, no live writes.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require(require.resolve('playwright',{paths:[__dirname]}));
(async()=>{
 const root=path.resolve(__dirname,'../../web'),out=path.resolve(process.argv[2]||'/tmp/powercomm-point-file-progress');fs.mkdirSync(out,{recursive:true});
 await build({stdin:{contents:`import React from 'react';import {createRoot} from 'react-dom/client';import './workspaces/engineering/engineering.css';import './app/management-theme.css';import './app/central-theme.css';import {ProjectSetup} from './workspaces/engineering/ProjectSetup.jsx';function App(){const [business,setBusiness]=React.useState('forward'),[visible,setVisible]=React.useState(true);window.importTestContext=(business,visible=true)=>{setBusiness(business);setVisible(visible)};return <main className="pc-app-shell eg-app"><button id="outside" onClick={()=>document.body.dataset.outside='clicked'}>其他页面</button><ProjectSetup key={business} context={{business,visible,singlePage:true,project:{projectId:'project-1',name:'采集工程',status:'pending_activation',rowVersion:'1'},revisionId:'draft-1',actorUserId:'actor-1',epoch:1,csrfToken:'test',onPendingChange:value=>document.body.dataset.pending=String(value)}}/></main>};createRoot(document.getElementById('root')).render(<App/>);`,resolveDir:root,loader:'jsx'},bundle:true,outfile:path.join(out,'fixture.js'),format:'esm',define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},loader:{'.svg':'dataurl','.png':'dataurl','.html':'text'},logLevel:'silent'});
 let browser;
 try{
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const page=await browser.newPage({viewport:{width:1366,height:768}}),errors=[],checks=[],writes=[];let mode='valid',business='forward',releaseCheck;
  page.on('pageerror',error=>errors.push(error.message));
  await page.addInitScript(()=>{const read=File.prototype.arrayBuffer;File.prototype.arrayBuffer=async function(){if(window.holdRead)await new Promise(resolve=>window.releaseRead=resolve);return read.call(this)};});
  await page.route('**/*',async route=>{
   const request=route.request(),url=new URL(request.url());
   if(url.origin!=='http://localhost')return route.abort();
   if(url.pathname==='/')return route.fulfill({contentType:'text/html',body:'<!doctype html><meta name="viewport" content="width=device-width,initial-scale=1"><link rel="stylesheet" href="/fixture.css"><div id="root"></div><script type="module" src="/fixture.js"></script>'});
   if(['/fixture.js','/fixture.css'].includes(url.pathname))return route.fulfill({contentType:url.pathname.endsWith('.css')?'text/css':'text/javascript',body:fs.readFileSync(path.join(out,url.pathname))});
   if(url.pathname==='/api/v1/engineering/setup'&&request.method()==='GET')return route.fulfill({json:{schemaVersion:'1',projectId:'project-1',revisionId:'draft-1',projectName:'采集工程',projectRowVersion:'1',revisionRowVersion:'1',setupRowVersion:'1',pointCount:0,nodeIds:['node-1'],setup:{schemaVersion:1,projectId:'project-1',scheme:business,sources:[],drawings:[],resolutions:{}},generationCurrent:false,generationInputCurrent:false}});
   if(url.pathname==='/api/v1/engineering/check-point-file'){
    const body=request.postDataJSON(),scenario=mode;checks.push(body);assert.equal(request.headers()['x-csrf-token'],'test');
    await new Promise(resolve=>releaseCheck=resolve);
    if(scenario==='network')return route.abort('connectionfailed');
    if(scenario==='failure')return route.fulfill({status:503,json:{message:'点表检查暂时不可用，请重试。'}});
    const issues=scenario==='invalid'?[{code:'TYPE_ID_REQUIRED',message:'缺少类型标识',row:9999}]:[];
    return route.fulfill({json:{schemaVersion:'1',projectId:'project-1',channelId:body.channelId,fileId:body.file.fileId,sha256:body.file.sha256,valid:!issues.length,generationEligible:false,issueCount:issues.length,issues,files:[]}});
   }
   writes.push(url.pathname);return route.fulfill({status:500,json:{message:'Unexpected request'}});
  });
  await page.goto('http://localhost/');
  const upload={name:'一万点采集表.xlsx',mimeType:'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet',buffer:fs.readFileSync(path.resolve(__dirname,'../fixtures/pointtables/automatic-multisheet-10000.xlsx'))};
  async function locked(title){
   const dialog=page.getByRole('dialog',{name:title,exact:true});await dialog.waitFor();
   assert.equal(await dialog.getByRole('progressbar',{name:'点表加载进度'}).getAttribute('value'),null,'indeterminate progress must not invent percentages');
   await page.keyboard.press('Escape');assert.equal(await dialog.isVisible(),true,'Escape cannot dismiss an active import');
   assert.equal(await dialog.getByRole('button',{name:'关闭',exact:true}).count(),0);
   const box=await page.locator('#outside').boundingBox();await page.mouse.click(box.x+box.width/2,box.y+box.height/2);assert.equal(await page.locator('body').getAttribute('data-outside'),null,'modal blocks outside navigation');
   for(let i=0;i<4;i++){await page.keyboard.press('Tab');assert.ok(await dialog.evaluate(node=>node===document.activeElement||node.contains(document.activeElement)),'keyboard focus stays inside progress dialog');}
   assert.equal(await page.getByRole('dialog',{name:'添加采集通道',exact:true}).getByRole('button',{name:'添加',exact:true}).isDisabled(),true);
   return dialog;
  }
  for(const name of ['forward','central','auxiliary']){
   business=name;await page.evaluate(name=>window.importTestContext(name),name);await page.getByRole('button',{name:'添加采集通道',exact:true}).click();
   await page.evaluate(()=>window.holdRead=true);const before=checks.length;
   await page.getByLabel('装置 1 的点表',{exact:true}).setInputFiles(upload);await locked('正在读取点表');assert.equal(checks.length,before);
   await page.evaluate(()=>{window.holdRead=false;window.releaseRead()});await locked('正在检查点表');assert.equal(checks.length,before+1);
   for(const size of [{width:1920,height:1080},{width:1366,height:768},{width:390,height:844}]){
    await page.setViewportSize(size);const dialog=page.getByRole('dialog',{name:'正在检查点表',exact:true});assert.ok(await dialog.evaluate(node=>{const box=node.getBoundingClientRect();return box.left>=0&&box.right<=innerWidth&&box.top>=0&&box.bottom<=innerHeight}));assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1));
    await page.screenshot({path:path.join(out,`${name}-loading-${size.width}.png`),fullPage:true});
   }
   await page.evaluate(()=>document.documentElement.style.zoom='2');await page.setViewportSize({width:1366,height:768});assert.ok(await page.getByRole('dialog',{name:'正在检查点表',exact:true}).evaluate(node=>{const box=node.getBoundingClientRect();return box.left>=0&&box.right<=innerWidth&&box.top>=0&&box.bottom<=innerHeight}));await page.screenshot({path:path.join(out,`${name}-loading-css200.png`),fullPage:true});await page.evaluate(()=>document.documentElement.style.zoom='');
   releaseCheck();await page.getByRole('dialog',{name:'正在检查点表',exact:true}).waitFor({state:'hidden'});const editor=page.getByRole('dialog',{name:'添加采集通道',exact:true});assert.equal(await editor.getByRole('button',{name:'添加',exact:true}).isEnabled(),true);assert.ok(await editor.evaluate(node=>node.contains(document.activeElement)),'focus returns to the channel editor');await editor.getByLabel(/装置 IP 地址$/).fill('192.0.2.10');await editor.getByRole('button',{name:'添加',exact:true}).click();assert.equal(await page.getByRole('dialog').count(),0);assert.equal(checks.length,before+1);
  }
  // Failure/invalid input unlocks the editor, preserves the selected file and can retry.
  for(const scenario of ['failure','network','invalid','valid']){
   mode=scenario;await page.getByRole('button',{name:/^编辑/}).click();const editor=page.getByRole('dialog',{name:'编辑采集通道',exact:true});
   await editor.getByLabel(`替换 ${upload.name}`,{exact:true}).setInputFiles(upload);await page.getByRole('dialog',{name:'正在检查点表',exact:true}).waitFor();releaseCheck();
   await page.getByRole('dialog',{name:'正在检查点表',exact:true}).waitFor({state:'hidden'});
   if(scenario!=='valid'){const notice=page.getByRole('dialog',{name:['failure','network'].includes(scenario)?'点表检查未完成':'点表检查未通过',exact:true});await notice.waitFor();await notice.getByRole('button',{name:'知道了',exact:true}).click();}
   assert.equal(await editor.getByLabel(`替换 ${upload.name}`,{exact:true}).isEnabled(),true);await editor.getByRole('button',{name:'取消',exact:true}).click();
  }
  // A reply after leaving the context cannot open a stale error dialog.
  mode='invalid';await page.getByRole('button',{name:/^编辑/}).click();await page.getByLabel(`替换 ${upload.name}`,{exact:true}).setInputFiles(upload);await page.getByRole('dialog',{name:'正在检查点表',exact:true}).waitFor();await page.evaluate(()=>window.importTestContext('auxiliary',false));releaseCheck();await page.getByRole('dialog',{name:'正在检查点表',exact:true}).waitFor({state:'hidden'});assert.equal(await page.getByRole('dialog',{name:'点表检查未通过',exact:true}).count(),0);
  assert.deepEqual(writes,[]);assert.deepEqual(errors,[]);console.log('PASS: 3 businesses, read/check phases, pointer/keyboard/Escape locks, single request, success/failure/retry, stale response, 3 viewports and CSS 200%');
 }finally{await browser?.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
