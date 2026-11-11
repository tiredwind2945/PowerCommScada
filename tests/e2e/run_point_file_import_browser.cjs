#!/usr/bin/env node
// File import checks use intercepted APIs; no live engineering data is saved.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require(require.resolve('playwright',{paths:[__dirname]}));
(async()=>{
 const root=path.resolve(__dirname,'../../web'),out=path.resolve(process.argv[2]||'/tmp/powercomm-point-file-import');fs.mkdirSync(out,{recursive:true});
 await build({stdin:{contents:`import React from 'react';import {createRoot} from 'react-dom/client';import './workspaces/engineering/engineering.css';import './app/management-theme.css';import {ProjectSetup} from './workspaces/engineering/ProjectSetup.jsx';createRoot(document.getElementById('root')).render(<ProjectSetup context={{business:'forward',visible:true,singlePage:true,project:{projectId:'project-1',name:'采集工程',status:'pending_activation',rowVersion:'1'},revisionId:'draft-1',actorUserId:'actor-1',epoch:1,csrfToken:'test'}}/>);`,resolveDir:root,loader:'jsx'},bundle:true,outfile:path.join(out,'fixture.js'),format:'esm',define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},loader:{'.svg':'dataurl','.png':'dataurl','.html':'text'},logLevel:'silent'});
 let browser;try{
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const page=await browser.newPage({viewport:{width:1280,height:900}}),checks=[],writes=[],errors=[];let scenario='valid';
  page.on('pageerror',e=>errors.push(e.message));
  await page.route('**/*',async route=>{
   const url=new URL(route.request().url());if(url.origin!=='http://localhost')return route.abort();
   if(url.pathname==='/')return route.fulfill({contentType:'text/html',body:'<!doctype html><meta name="viewport" content="width=device-width,initial-scale=1"><link rel="stylesheet" href="/fixture.css"><main class="pc-app-shell eg-app"><div id="root"></div></main><script type="module" src="/fixture.js"></script>'});
   if(['/fixture.js','/fixture.css'].includes(url.pathname))return route.fulfill({contentType:url.pathname.endsWith('.css')?'text/css':'text/javascript',body:fs.readFileSync(path.join(out,url.pathname))});
   if(url.pathname==='/api/v1/engineering/setup'&&route.request().method()==='GET')return route.fulfill({json:{schemaVersion:'1',projectId:'project-1',revisionId:'draft-1',projectName:'采集工程',projectRowVersion:'1',revisionRowVersion:'1',setupRowVersion:'1',pointCount:0,nodeIds:['node-1'],setup:{schemaVersion:1,projectId:'project-1',scheme:'forward',sources:[],drawings:[],resolutions:{}},generationCurrent:false,generationInputCurrent:false}});
   if(url.pathname==='/api/v1/engineering/check-point-file'){
    const body=route.request().postDataJSON();checks.push(body);assert.equal(route.request().headers()['x-csrf-token'],'test');
    assert.equal(body.file.autoRecognize,true);assert.equal(body.file.ioaStart,1);assert.equal(body.operationId,undefined);
    if(scenario==='unavailable')return route.fulfill({status:503,json:{message:'点表检查暂时不可用，请重试。'}});
    const invalid=scenario==='invalid';const issues=invalid?[{code:'TYPE_ID_REQUIRED',message:'缺少类型标识',row:32,channelId:body.channelId,fileId:body.file.fileId}]:[];
    return route.fulfill({json:{schemaVersion:'1',projectId:'project-1',channelId:body.channelId,fileId:body.file.fileId,sha256:body.file.sha256,valid:!invalid,generationEligible:false,issueCount:invalid?25:0,issues,files:[]}});
   }
   if(url.pathname.startsWith('/api/')){writes.push(url.pathname);return route.fulfill({status:500,json:{message:'Unexpected write'}});}
   return route.abort();
  });
  await page.goto('http://localhost/');await page.getByRole('button',{name:'发布',exact:true}).waitFor();
  await page.getByLabel('装置 1 的点表',{exact:true}).setInputFiles({name:'valid.csv',mimeType:'text/csv',buffer:Buffer.from('name,type\n状态,single_point\n')});
  await page.waitForFunction(()=>document.querySelector('.ps-heading-actions button')&&!document.querySelector('.ps-heading-actions button').disabled);
  assert.equal(checks.length,1);assert.equal(await page.getByRole('dialog').count(),0,'valid imports stay quiet');
  assert.equal(await page.getByText(/单份点表最多|全部合计最多/).count(),0);
  scenario='invalid';await page.getByLabel('替换 valid.csv',{exact:true}).setInputFiles({name:'invalid.csv',mimeType:'text/csv',buffer:Buffer.from('name,type\n状态,invalid\n')});
  const dialog=page.getByRole('dialog',{name:'点表检查未通过'});await dialog.waitFor();
  await dialog.getByText('invalid.csv',{exact:true}).waitFor();await dialog.getByText(/第 32 行：缺少类型标识/).waitFor();await dialog.getByText(/共 25 项问题/).waitFor();
  await page.screenshot({path:path.join(out,'point-file-import-invalid.png'),fullPage:true});
  await dialog.getByRole('button',{name:'知道了',exact:true}).click();assert.equal(await page.getByLabel('替换 invalid.csv',{exact:true}).count(),1,'invalid content stays editable locally');
  const before=checks.length;
  await page.getByLabel('替换 invalid.csv',{exact:true}).setInputFiles({name:'wrong.csv',mimeType:'text/csv',buffer:Buffer.alloc(2*1024*1024+1,32)});
  await page.getByRole('dialog',{name:'点表检查未完成'}).getByText(/2 MiB/).waitFor();assert.equal(checks.length,before,'size failures never call the check API');
  await page.getByRole('button',{name:'知道了',exact:true}).click();assert.equal(await page.getByLabel('替换 invalid.csv',{exact:true}).count(),1,'rejected replacement preserves the existing file');
  scenario='unavailable';await page.getByLabel('替换 invalid.csv',{exact:true}).setInputFiles({name:'retry.csv',mimeType:'text/csv',buffer:Buffer.from('name,type\n状态,single_point\n')});
  await page.getByRole('dialog',{name:'点表检查未完成'}).getByText(/暂时不可用/).waitFor();
  assert.deepEqual(writes,[],'import checks never initialize, save, generate or publish');assert.deepEqual(errors,[]);
  await page.setViewportSize({width:390,height:844});assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1),'dialog fits narrow screens');
  await page.screenshot({path:path.join(out,'point-file-import-mobile.png'),fullPage:true});
  console.log('PASS: import/replace checks, immediate error dialog, quiet valid import, size failure, unavailable check and zero writes');
 }finally{await browser?.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
