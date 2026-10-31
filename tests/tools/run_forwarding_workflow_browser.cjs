#!/usr/bin/env node
// Actual SCADA editor + shared workflow, isolated component fixture, no live server.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const http = require('node:http');
const {pathToFileURL} = require('node:url');
const {build} = require(require.resolve('esbuild', {paths:[path.resolve(__dirname,'../../web')]}));
const {chromium} = require(require.resolve('playwright', {paths:[path.resolve(__dirname,'../e2e')]}));
(async () => {
  const root=path.resolve(__dirname,'../../web'), out=path.resolve(process.argv[2] || '/tmp/powercomm-forwarding-workflow');
  fs.mkdirSync(out,{recursive:true});
  await build({stdin:{contents:`import React from 'react'; import {createRoot} from 'react-dom/client'; import {ForwardingEditor} from './features/forwarding/ForwardingEditor.jsx'; createRoot(document.getElementById('root')).render(<ForwardingEditor context={{projectId:'project-1',revisionId:'draft-1',actorUserId:'actor-1',csrfToken:'fixture-csrf',visible:true,editable:true}}/>);`,resolveDir:root,loader:'jsx'},bundle:true,outfile:path.join(out,'fixture.js'),format:'esm',logLevel:'silent'});
  const server=http.createServer((req,res)=>{
    if(req.url==='/'){res.setHeader('content-type','text/html');res.end('<!doctype html><meta name="viewport" content="width=device-width,initial-scale=1"><link rel="stylesheet" href="/fixture.css"><div id="root"></div><script type="module" src="/fixture.js"></script>');return;}
    if(!['/fixture.js','/fixture.css'].includes(req.url)){res.writeHead(404);res.end();return;}
    res.setHeader('content-type',req.url.endsWith('.css')?'text/css':'text/javascript');res.end(fs.readFileSync(path.join(out,req.url)));
  });
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  let browser;
  try {
    const {emptyConfiguration,createDestination}=await import(pathToFileURL(path.join(root,'features/forwarding/model.mjs')).href);
    let configuration=emptyConfiguration('project-1');configuration.destinations.push(createDestination('udpSender','node-1'));
    let revision='3',version='2',pending=null,conflict=false; const writes=[],lookups=[],errors=[];
    browser=await chromium.launch({headless:true,executablePath:'/usr/bin/google-chrome'});
    const page=await browser.newPage({viewport:{width:1280,height:900}});page.setDefaultTimeout(10000);
    page.on('pageerror',e=>errors.push(e.message));
    const receipt=()=>({schemaVersion:1,projectId:'project-1',revisionId:'draft-1',operationId:pending.operationId,configurationRowVersion:version,revisionRowVersion:revision,contentSha256:'a'.repeat(64),replayed:true});
    await page.route('**/api/**',async route=>{
      const req=route.request(),url=new URL(req.url());let status=200,body;
      assert.ok(url.pathname.startsWith('/api/v1/forwarding/'),'no Forward local management API');
      if(url.pathname==='/api/v1/forwarding/draft' && req.method()==='PUT'){
        const bodyIn=req.postDataJSON();writes.push(bodyIn);assert.equal(bodyIn.expectedRevisionRowVersion,revision);assert.equal(bodyIn.expectedConfigurationRowVersion,version);
        assert.equal(req.headers()['x-csrf-token'],'fixture-csrf');
        if(conflict){status=409;body={message:'并发版本冲突'};}
        else {pending=bodyIn;configuration=bodyIn.configuration;revision='4';version='3';status=503;body={message:'保存回执暂不可用'};}
      } else if(url.pathname==='/api/v1/forwarding/draft') body={schemaVersion:1,projectId:'project-1',revisionId:'draft-1',revisionRowVersion:revision,configurationRowVersion:version,contentSha256:'a'.repeat(64),configuration};
      else if(url.pathname==='/api/v1/forwarding/sources')body={schemaVersion:1,projectId:'project-1',revisionId:'draft-1',revisionRowVersion:revision,nodes:[{nodeId:'node-1'}],points:[{pointId:'p1',name:'温度',type:'analog',unit:'℃',sourceStatus:'active',sources:[{bindingId:'b1',channelId:'c1',nodeId:'node-1',enabled:true,ioa:1,typeId:13}]}],nextAfterPointId:''};
      else if(url.pathname==='/api/v1/forwarding/operations'){lookups.push(url.searchParams.get('operationId'));assert.equal(lookups.at(-1),pending.operationId);body=receipt();}
      else {status=404;body={message:'fixture endpoint not supplied'};}
      await route.fulfill({status,contentType:'application/json',body:JSON.stringify(body)});
    });
    await page.goto(`http://127.0.0.1:${server.address().port}`);
    await page.getByLabel('目标名称',{exact:true}).fill('统一流程目标');
    await page.getByRole('button',{name:'2. 源点与输出地址',exact:true}).click();
    await page.getByRole('button',{name:'刷新源点与通道'}).click();
    await page.getByText('温度',{exact:true}).waitFor();
    const csv=page.getByLabel('选择转发点表');
    await csv.setInputFiles({name:'invalid.csv',mimeType:'text/csv',buffer:Buffer.from('pointId,key\np1,temperature\nmissing,other')});
    await page.getByText(/未在当前已读取源点页中找到/).waitFor();
    assert.equal(await page.getByText('输出地址 · 0 个映射').count(),1,'invalid file must not apply any row');
    await csv.setInputFiles({name:'valid.csv',mimeType:'text/csv',buffer:Buffer.from('pointId,key\np1,temperature')});
    await page.getByText(/已将 1 条映射加入本地编辑区/).waitFor();
    assert.equal(await page.getByLabel('UDP 输出键').inputValue(),'temperature');
    assert.equal(writes.length,0,'import must not save');
    await page.getByRole('button',{name:'下一步：发送策略',exact:true}).click();
    await page.getByLabel('发送方式',{exact:true}).selectOption('everyUpdate');
    await page.getByRole('button',{name:'4. 检查与保存',exact:true}).click();
    assert.equal(writes.length,0);
    await page.getByRole('button',{name:'保存转发草稿',exact:true}).first().click();
    await page.getByText('保存结果未知。请查询原操作，核验前不能再次保存。',{exact:true}).waitFor();
    assert.equal(writes.length,1);assert.equal(await page.getByRole('button',{name:'保存转发草稿',exact:true}).first().isDisabled(),true);
    await page.getByRole('button',{name:'1. 目标连接',exact:true}).click();
    assert.equal(await page.getByLabel('目标名称',{exact:true}).inputValue(),'统一流程目标');assert.equal(await page.getByLabel('目标名称',{exact:true}).isDisabled(),true);
    await page.reload();await page.getByRole('button',{name:'查询原转发保存操作',exact:true}).click();
    await page.getByText(/转发草稿已保存，配置版本 3/).waitFor();
    assert.deepEqual(lookups,[writes[0].operationId]);assert.equal(writes.length,1);
    assert.equal(await page.getByLabel('目标名称',{exact:true}).inputValue(),'统一流程目标');
    assert.equal(configuration.destinations[0].sendPolicy.mode,'everyUpdate');
    conflict=true;await page.getByLabel('目标名称',{exact:true}).fill('冲突时保留');
    await page.getByRole('button',{name:'保存转发草稿',exact:true}).first().click();
    await page.getByText('并发版本冲突',{exact:true}).waitFor();
    await page.getByRole('button',{name:'3. 发送策略',exact:true}).click();await page.getByRole('button',{name:'1. 目标连接',exact:true}).click();
    assert.equal(await page.getByLabel('目标名称',{exact:true}).inputValue(),'冲突时保留');assert.equal(await page.getByLabel('目标名称',{exact:true}).isDisabled(),true);
    await page.screenshot({path:path.join(out,'central-workflow.png'),fullPage:true});
    await page.setViewportSize({width:390,height:844});assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1));
    await page.screenshot({path:path.join(out,'central-mobile.png'),fullPage:true});
    assert.deepEqual(errors,[]);
    fs.writeFileSync(path.join(out,'report.json'),JSON.stringify({passed:true,evidence:'isolated actual SCADA component with mocked HTTP, not production service acceptance',checks:['four-step edit retains input; no automatic persistence','dual CAS and CSRF kept','unknown save blocks writes; reload queries original operation','conflict retains input across steps; no retry write','390px layout']},null,2));
    console.log('PASS: SCADA shared workflow, original operation recovery and conflict preservation');
  } finally {if(browser)await browser.close();server.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
