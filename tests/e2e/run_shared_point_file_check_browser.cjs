#!/usr/bin/env node
// The production acquisition editor, with identical bounded HTTP evidence.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require('playwright');
(async()=>{
 const root=path.resolve(__dirname,'../../web'),out=process.argv[2]||'/tmp/shared-point-file-check-ui';fs.mkdirSync(out,{recursive:true});
 await build({stdin:{resolveDir:root,loader:'jsx',contents:`import React from 'react';import {createRoot} from 'react-dom/client';import {ProjectSetup} from './workspaces/engineering/ProjectSetup.jsx';import './workspaces/engineering/engineering.css';import './app/management-theme.css';import './app/central-theme.css';createRoot(document.getElementById('root')).render(<ProjectSetup context={{business:window.business,visible:true,singlePage:true,project:{projectId:'p',name:'采集工程',status:'pending_activation',rowVersion:'1'},revisionId:'r',actorUserId:'engineer',epoch:1,csrfToken:'csrf'}}/>);`},bundle:true,outfile:path.join(out,'fixture.js'),format:'esm',define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},loader:{'.glb':'empty','.svg':'dataurl','.png':'dataurl','.html':'text'},logLevel:'silent'});
 const browser=await chromium.launch({headless:true,executablePath:'/usr/bin/google-chrome',args:['--no-sandbox','--disable-dev-shm-usage']});
 try{
  for(const business of ['forward','auxiliary','central'])for(const width of [1366,1920]){
   const page=await browser.newPage({viewport:{width,height:900}}),errors=[],checks=[],writes=[];let scenario='valid';page.on('pageerror',e=>errors.push(e.message));
   await page.route('**/*',async route=>{
    const request=route.request(),url=new URL(request.url());
    if(url.origin!=='http://localhost')return route.abort();
    if(url.pathname==='/')return route.fulfill({contentType:'text/html',body:`<!doctype html><meta name=viewport content='width=device-width'><link rel=stylesheet href=/fixture.css><main class='pc-app-shell eg-app'><div id=root></div></main><script>window.business=${JSON.stringify(business)}</script><script type=module src=/fixture.js></script>`});
    if(['/fixture.js','/fixture.css'].includes(url.pathname))return route.fulfill({contentType:url.pathname.endsWith('css')?'text/css':'text/javascript',body:fs.readFileSync(path.join(out,url.pathname.slice(1)))});
    if(url.pathname==='/api/v1/engineering/setup'&&request.method()==='GET')return route.fulfill({json:{schemaVersion:'1',projectId:'p',revisionId:'r',projectName:'采集工程',projectRowVersion:'1',revisionRowVersion:'1',setupRowVersion:'1',nodeIds:['node-1'],generationCurrent:false,generationInputCurrent:false,setup:{schemaVersion:1,projectId:'p',scheme:business,sources:[],drawings:[],resolutions:{}}}});
    if(url.pathname==='/api/v1/engineering/check-point-file'){
     const body=request.postDataJSON();checks.push(body);assert.equal(request.headers()['x-csrf-token'],'csrf');assert.equal(body.file.autoRecognize,true);
     const issues=scenario==='gap'?[{code:'POINT_NUMBER_SEQUENCE_GAP',message:'遥信第 3 行的点号不连续：上一条为 7，本条为 9，缺少 8。请补全顺序后重新导入。',row:3}]:scenario==='invalid'?[{code:'TYPE_ID_REQUIRED',message:'缺少类型标识',row:32}]:scenario==='sheets'&&!body.file.sheetName?[{code:'SHEET_REQUIRED',message:'请选择工作表',row:0}]:[];
     const warnings=scenario==='warning'?[{code:'SHEET_SKIPPED',message:'说明工作表未导入'}]:[];
     return route.fulfill({json:{schemaVersion:'1',projectId:'p',channelId:body.channelId,fileId:body.file.fileId,sha256:body.file.sha256,valid:issues.length===0,generationEligible:false,issueCount:issues.length,issues:issues.map(issue=>({...issue,channelId:body.channelId,fileId:body.file.fileId})),warnings,files:[{fileId:body.file.fileId,channelId:body.channelId,sheetName:body.file.sheetName,sheets:[{name:'工作表 A'},{name:'工作表 B'}],headers:[{index:0,name:'名称'},{index:1,name:'类型'}],mapping:{name:0,typeId:1},sampleRows:[{row:2,cells:['开关','1'],plannedIoa:1,ioaSource:'sequence'}],excludedRows:0}]}});
    }
    if(url.pathname.startsWith('/api/')){writes.push([request.method(),url.pathname]);return route.fulfill({status:500,json:{message:'Unexpected request'}});}
    return route.abort();
   });
   await page.goto('http://localhost');await page.getByRole('button',{name:'添加采集通道',exact:true}).click();
   const editor=page.getByRole('dialog',{name:'添加采集通道'}),upload=editor.locator('input[type=file]').first();
   const choose=async name=>{const response=page.waitForResponse(r=>r.url().includes('check-point-file'));await upload.setInputFiles({name,mimeType:name.endsWith('xlsx')?'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet':'text/csv',buffer:Buffer.from('name,typeId\nSwitch,1\n')});await response;};
   scenario='gap';await choose('new-gap.csv');const newGap=page.getByRole('dialog',{name:'点表检查未通过'});
   await newGap.getByText(/此次点表未导入/).waitFor();await newGap.getByRole('button',{name:'知道了'}).click();
   assert.equal(await editor.getByText('new-gap.csv',{exact:true}).count(),0);
   scenario='valid';
   await choose('valid.csv');
   assert.equal(await page.getByRole('dialog',{name:'点表检查未通过'}).count(),0);
   scenario='invalid';await choose('invalid.csv');
   const invalid=page.getByRole('dialog',{name:'点表检查未通过'});await invalid.getByText(/第 32 行：缺少类型标识/).waitFor();await invalid.getByRole('button',{name:'知道了'}).click();
   scenario='gap';await choose('gap.csv');
   const gap=page.getByRole('dialog',{name:'点表检查未通过'});await gap.getByText(/缺少 8。请补全顺序后重新导入。/).waitFor();
   await gap.getByText('此次点表未导入，请在原 Excel 中补全连续序号后重新选择文件。',{exact:true}).waitFor();
   await page.screenshot({path:path.join(out,`${business}-${width}-gap.png`),fullPage:true});await gap.getByRole('button',{name:'知道了'}).click();
   assert.equal(await editor.getByText('gap.csv',{exact:true}).count(),0);await editor.getByText('invalid.csv',{exact:true}).first().waitFor();
   scenario='valid';await choose('fixed.csv');assert.equal(await page.getByRole('dialog',{name:'点表检查未通过'}).count(),0);
   scenario='warning';await choose('warning.xlsx');await editor.locator('.pf-warning').click();await page.locator('.pf-issues').getByText('说明工作表未导入').waitFor();await page.keyboard.press('Escape');
   scenario='sheets';await choose('sheets.xlsx');const missing=page.getByRole('dialog',{name:'点表检查未通过'});
   await missing.getByText(/请选择工作表/).waitFor();await missing.getByText('请在对应点表旁选择工作表，并确认表头行。',{exact:true}).waitFor();await missing.getByRole('button',{name:'知道了'}).click();
   const sheet=editor.getByLabel('sheets.xlsx 工作表',{exact:true});await sheet.selectOption('工作表 B');await page.getByText('所选工作表内容检查通过；工程生成和发布仍需检查。',{exact:true}).waitFor();
   assert.equal(checks.at(-1).file.sheetName,'工作表 B');assert.equal(checks.length,8);assert.deepEqual(writes,[]);assert.deepEqual(errors,[]);
   assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1));await page.screenshot({path:path.join(out,`${business}-${width}.png`),fullPage:true});await page.close();
   console.log(JSON.stringify({business,width,sharedEditor:true,errorRow:true,sequenceGap:true,reimport:true,warnings:true,sheetSelection:true,noWrites:true,passed:true}));
  }
 }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
