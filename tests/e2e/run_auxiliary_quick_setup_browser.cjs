#!/usr/bin/env node
// Real auxiliary creation component and client; HTTP responses are isolated fixtures.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const http=require('node:http');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require(require.resolve('playwright',{paths:[path.resolve(__dirname,'.')]}));
(async()=>{
 const root=path.resolve(__dirname,'../../web'),out=path.resolve(process.argv[2]||'/tmp/powercomm-auxiliary-quick');fs.mkdirSync(out,{recursive:true});
 await build({stdin:{resolveDir:root,loader:'jsx',contents:`import React from 'react';import {createRoot} from 'react-dom/client';import {AuxiliaryCreation} from './features/auxiliary/engineering/AuxiliaryCreation.jsx';
 const initialState={schemaVersion:'1',projectId:'fixture-project',revisionId:'draft-1',projectName:'辅控验证',revisionRowVersion:'3',setupRowVersion:'2',nodeIds:['node-1'],setup:{schemaVersion:1,projectId:'fixture-project',scheme:'auxiliary',sources:[],drawings:[],resolutions:{}}};
 const context={project:{projectId:'fixture-project',name:'辅控验证',rowVersion:'1'},revisionId:'draft-1',csrfToken:'fixture-csrf',epoch:1,onPendingChange:value=>document.body.dataset.pending=String(value),onCommitted:()=>document.body.dataset.committed='true'};
 createRoot(document.getElementById('root')).render(<AuxiliaryCreation context={context} initialState={initialState} onPreview={()=>{}} onBack={()=>document.body.dataset.back='true'}/>);`},bundle:true,outfile:path.join(out,'fixture.js'),format:'esm',loader:{'.svg':'dataurl'},logLevel:'silent'});
 const server=http.createServer((req,res)=>{if(req.url==='/'){res.setHeader('content-type','text/html');res.end('<!doctype html><meta name="viewport" content="width=device-width,initial-scale=1"><link rel="stylesheet" href="/fixture.css"><div id="root"></div><script type="module" src="/fixture.js"></script>');return;}if(!['/fixture.js','/fixture.css'].includes(req.url)){res.writeHead(404);res.end();return;}res.setHeader('content-type',req.url.endsWith('.css')?'text/css':'text/javascript');res.end(fs.readFileSync(path.join(out,req.url)));});
 await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));let browser;
 try{
  let state={schemaVersion:'1',projectId:'fixture-project',revisionId:'draft-1',projectName:'辅控验证',revisionRowVersion:'3',setupRowVersion:'2',nodeIds:['node-1'],setup:{schemaVersion:1,projectId:'fixture-project',scheme:'auxiliary',sources:[],drawings:[],resolutions:{}}};
  const calls=[],errors=[];let conflict=true;
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const page=await browser.newPage({viewport:{width:1440,height:1000}});page.setDefaultTimeout(12000);page.on('pageerror',error=>errors.push(error.message));
  await page.route('**/api/**',async route=>{
   const request=route.request(),url=new URL(request.url()),fields=request.method()==='POST'?request.postDataJSON():null;
   calls.push({path:url.pathname,method:request.method(),fields});let body,status=200;
   if(url.pathname==='/api/v1/engineering/check-point-file'){
    assert.equal(fields.file.autoRecognize,true);assert.equal(request.headers()['x-csrf-token'],'fixture-csrf');
    const f=fields.file,needsSheet=f.name==='multi.xlsx'&&!f.sheetName,issues=needsSheet?[{code:'SHEET_REQUIRED',message:'请选择工作表',row:0,channelId:fields.channelId,fileId:f.fileId}]:[];
    body={schemaVersion:'1',projectId:'fixture-project',channelId:fields.channelId,fileId:f.fileId,sha256:f.sha256,valid:!issues.length,generationEligible:false,issueCount:issues.length,issues,warnings:f.name==='warn.xlsx'?[{code:'SHEET_SKIPPED',message:'其他工作表未处理'}]:[],files:[{channelId:fields.channelId,fileId:f.fileId,sheetName:f.sheetName,sheets:f.name==='multi.xlsx'?[{name:'A'},{name:'B'}]:[],headers:[],sampleRows:[]}]};
   }else if(url.pathname==='/api/v1/engineering/pdf-upload')body={schemaVersion:'1',projectId:'fixture-project',uploadId:fields.uploadId,fileId:fields.fileId,sha256:fields.sha256,nextOffset:fields.totalBytes,complete:true};
   else if(url.pathname==='/api/v1/engineering/setup'&&request.method()==='POST'){
    assert.equal(fields.expectedRevisionRowVersion,'3');assert.equal(fields.expectedSetupRowVersion,'2');assert.equal(request.headers()['x-csrf-token'],'fixture-csrf');
    if(conflict){status=409;body={message:'模拟草稿版本冲突'};}
    else{state={...state,setup:fields.setup,revisionRowVersion:'4',setupRowVersion:'3'};body={schemaVersion:'1',projectId:'fixture-project',revisionId:'draft-1',action:'save',operationId:fields.operationId,revisionRowVersion:'4',setupRowVersion:'3'};}
   }else if(url.pathname==='/api/v1/engineering/setup'&&request.method()==='GET')body=state;
   else if(url.pathname==='/api/v1/engineering/plan')body={schemaVersion:'1',projectId:'fixture-project',revisionId:'draft-1',revisionRowVersion:'4',setupRowVersion:'3',ready:false,issues:[{message:'模拟点表检查未通过'}],files:[],candidates:[],channels:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64),equipmentCount:0,screenCount:0};
   else {status=404;body={message:'夹具没有此接口'};}
   await route.fulfill({status,contentType:'application/json',body:JSON.stringify(body)});
  });
  await page.goto(`http://127.0.0.1:${server.address().port}`);
  await page.getByLabel('选择 采集来源 1 的点表').setInputFiles({name:'warn.xlsx',mimeType:'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet',buffer:Buffer.from('warning-fixture')});
  await page.locator('.np-file').filter({hasText:'warn.xlsx'}).getByText('存在待核对项 · 查看详情').click();await page.getByText('其他工作表未处理').waitFor();assert.equal(await page.getByRole('dialog',{name:'点表检查提示'}).count(),0);await page.getByRole('button',{name:'移除 warn.xlsx'}).click();assert.equal(await page.getByText('其他工作表未处理').count(),0);
  await page.getByLabel('选择 采集来源 1 的点表').setInputFiles({name:'multi.xlsx',mimeType:'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet',buffer:Buffer.from('fixture')});
  await page.getByRole('dialog',{name:'点表检查未通过'}).getByText(/请选择工作表/).waitFor();await page.getByRole('button',{name:'知道了'}).click();
  await page.getByLabel('multi.xlsx 工作表名称').selectOption('A');await page.waitForFunction(()=>!document.querySelector('fieldset.np-form-fields').disabled);
  assert.equal(calls.filter(c=>c.path.endsWith('/check-point-file')).at(-1).fields.file.sheetName,'A');
  await page.getByRole('button',{name:'移除 multi.xlsx'}).click();
  await page.getByLabel('选择 采集来源 1 的点表').setInputFiles({name:'points.csv',mimeType:'text/csv',buffer:Buffer.from('name,ioa\n温度,1\n')});
  await page.getByLabel('选择 CAD 或 PDF 图纸').setInputFiles({name:'floor.pdf',mimeType:'application/pdf',buffer:Buffer.from('%PDF-1.4\n%%EOF')});
  await page.getByText('points.csv',{exact:true}).waitFor();await page.getByText('floor.pdf',{exact:true}).waitFor();
  await page.waitForFunction(()=>document.body.dataset.pending==='true');assert.equal(await page.getByRole('button',{name:'返回工程配置'}).isDisabled(),true);assert.ok(calls.every(call=>call.path.endsWith('/check-point-file')));
  await page.getByRole('button',{name:'下一步：工程信息'}).click();
  await page.getByLabel('所属站点 · 必填').fill('测试站');assert.equal(await page.getByText('仅采集监控',{exact:true}).count(),0,'auxiliary setup has a fixed collection-only scope');
  await page.getByRole('button',{name:'下一步：采集与检查'}).click();
  await page.getByLabel('采集协议 · 必选').selectOption('iec104');await page.getByLabel('装置 IP / 主机名').fill('192.168.10.5');
  assert.ok(calls.every(call=>call.path.endsWith('/check-point-file')),'file selection and filling never save or publish');
  await page.getByRole('button',{name:'检查并生成草稿'}).click();await page.getByText('模拟草稿版本冲突',{exact:true}).waitFor();
  assert.equal(await page.getByLabel('装置 IP / 主机名').inputValue(),'192.168.10.5');assert.equal(await page.locator('body').getAttribute('data-pending'),'true');
  assert.equal(calls.filter(c=>c.path.endsWith('/plan')).length,0);assert.equal(calls.filter(c=>c.path.endsWith('/generate')).length,0);
  conflict=false;await page.getByRole('button',{name:'检查并生成草稿'}).click();await page.locator('.np-pending li').filter({hasText:'模拟点表检查未通过'}).waitFor();
  const saved=calls.filter(c=>c.path==='/api/v1/engineering/setup'&&c.method==='POST').at(-1).fields.setup;
  assert.equal(saved.sources[0].remoteAddress,'192.168.10.5');assert.equal(saved.sources[0].files[0].name,'points.csv');assert.equal(saved.sources[0].files[0].autoRecognize,true);assert.equal(saved.drawings[0].name,'floor.pdf');
  assert.equal(calls.filter(c=>c.path.endsWith('/generate')).length,0);assert.ok(!calls.some(c=>/publish|activate/i.test(c.path)));
  await page.screenshot({path:path.join(out,'auxiliary-check.png'),fullPage:true});await page.setViewportSize({width:390,height:844});
  assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1));await page.screenshot({path:path.join(out,'auxiliary-mobile.png'),fullPage:true});assert.deepEqual(errors,[]);
  fs.writeFileSync(path.join(out,'report.json'),JSON.stringify({passed:true,evidence:'actual auxiliary component and client with mocked HTTP; not a live server or device acceptance',checks:['select point table and PDF before connection','pending edits guard exit','no write before explicit action','CAS conflict preserves input','failed plan blocks generate and publish','390px layout']},null,2));
  console.log(`PASS: auxiliary quick setup browser fixture; artifacts ${out}`);
 }finally{if(browser)await browser.close();server.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
