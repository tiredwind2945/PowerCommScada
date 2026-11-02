/* Formal recovery component in a local Vite harness, with controlled API failures.
 * It does not claim a browser + production database installation acceptance. */
const {chromium}=require('playwright'),assert=require('node:assert/strict');
const fs=require('node:fs'),path=require('node:path'),os=require('node:os');
(async()=>{
 const root=path.resolve(__dirname,'../..'),web=path.join(root,'web'),temporary=fs.mkdtempSync(path.join(os.tmpdir(),'observation-recovery-browser-'));
 let server,browser;
 try{
  const {build,preview}=await import(path.join(web,'node_modules/vite/dist/node/index.js'));
  const react=(await import(path.join(web,'node_modules/@vitejs/plugin-react/dist/index.js'))).default;
  fs.writeFileSync(path.join(temporary,'index.html'),'<div id="root"></div><script type="module" src="/main.jsx"></script>');
  fs.writeFileSync(path.join(temporary,'main.jsx'),`import React from 'react';import {createRoot} from 'react-dom/client';import {ObservationRecoveryPanel} from ${JSON.stringify(path.join(web,'features/alarms/ObservationRecoveryPanel.jsx'))};createRoot(document.getElementById('root')).render(<ObservationRecoveryPanel context={{visible:true,actorUserId:'operator',csrfToken:'csrf'}} projectId="project" nodes={['node']}/>);`);
  await build({root:temporary,configFile:false,plugins:[react()],resolve:{alias:[{find:/^react$/,replacement:path.join(web,'node_modules/react/index.js')},{find:/^react-dom$/,replacement:path.join(web,'node_modules/react-dom/index.js')},{find:/^react\/jsx-runtime$/,replacement:path.join(web,'node_modules/react/jsx-runtime.js')},{find:/^react-dom\/client$/,replacement:path.join(web,'node_modules/react-dom/client.js')},{find:/^react\/jsx-dev-runtime$/,replacement:path.join(web,'node_modules/react/jsx-dev-runtime.js')}]},build:{outDir:path.join(temporary,'dist'),emptyOutDir:true}});server=await preview({root:temporary,configFile:false,build:{outDir:path.join(temporary,'dist')},preview:{host:'127.0.0.1',port:0}});
  const url=`http://127.0.0.1:${server.httpServer.address().port}`;
  browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
  const page=await browser.newPage({viewport:{width:1280,height:1000}}),errors=[];page.on('pageerror',e=>errors.push(e.message));
  let prepared,installation,prepareCount=0,installCount=0,queryCount=0;
  const base='/api/v1/alarms/observation-recovery/';
  await page.route('**'+base+'**',async route=>{
   const request=route.request(),url=new URL(request.url()),endpoint=url.pathname.slice(base.length);
   const common={schemaVersion:1,projectId:'project',nodeId:'node'};
   if(endpoint==='boundaries'){
    const mono={streamId:'stream',captureId:'capture',monotonicEpoch:'clock',configRevision:'revision',rawPrefixPersisted:true,timingPolicy:'observationMonoV1',monoRuleCount:2,monoBound:true};
    return route.fulfill({json:{...common,boundaries:[
     {...mono,boundaryId:'start',nextSequence:'9007199254740993'},
     {...mono,boundaryId:'foreign',monotonicEpoch:'other-clock',nextSequence:'9007199254740994'},
     {...mono,boundaryId:'pending',monoBound:false,nextSequence:'9007199254740994'},
     {...mono,boundaryId:'legacy',timingPolicy:null,monoRuleCount:0,monoBound:false,nextSequence:'9007199254740994'},
     {...mono,boundaryId:'end',nextSequence:'9007199254740995'}],nextAfterBoundaryId:null}});
   }
   if(endpoint==='prepare'){
    ++prepareCount;prepared=request.postDataJSON();assert.equal(request.headers()['x-csrf-token'],'csrf');assert.equal(prepared.startBoundaryId,'start');assert.equal(prepared.endBoundaryId,'end');
    return route.fulfill({json:{...common,schemaVersion:2,timingPolicy:'observationMonoV1',knownRuleCount:2,indeterminateRuleCount:0,operationId:prepared.operationId,candidateComplete:true,fromSequence:'9007199254740993',throughSequence:'9007199254740995',states:[{},{}],transitions:[{}],blockers:[]}});
   }
   if(endpoint==='install'){
    ++installCount;const body=request.postDataJSON();assert.equal(body.operationId,prepared.operationId);
    if(!installation){installation=body;return route.abort('connectionreset');}
    assert.equal(body.installationId,installation.installationId);
    return route.fulfill({json:{...common,schemaVersion:2,operationId:body.operationId,installationId:body.installationId,sqlCommitted:true,targetCommitted:true,runtimeHandoffVerified:true,liveCurrent:false,consumerNextSequence:'9007199254740995',consumerRowVersion:'2',installedThroughSequence:'9007199254740995',coveredTailInputCount:2}});
   }
   if(endpoint==='installation'){
    ++queryCount;assert.equal(url.searchParams.get('installationId'),installation.installationId);
    return route.fulfill({json:{...common,schemaVersion:2,operationId:prepared.operationId,installationId:installation.installationId,sqlCommitted:true,targetCommitted:false,runtimeHandoffVerified:false,liveCurrent:false,consumerNextSequence:'9007199254740995',consumerRowVersion:'2',installedThroughSequence:'9007199254740995',coveredTailInputCount:2}});
   }
   throw new Error('Unexpected recovery request '+url);
  });
  await page.goto(url);await page.locator('summary').click();await page.getByLabel('Forward 节点',{exact:true}).fill('node');await page.getByRole('button',{name:'读取持久恢复边界',exact:true}).click();
  await page.getByRole('combobox',{name:/^起始边界/}).selectOption('start');
  await page.waitForFunction(()=>document.querySelectorAll('select')[1]?.querySelector('option[value="foreign"]')?.disabled===true);assert.equal(await page.getByRole('combobox',{name:/^结束边界/}).locator('option[value="foreign"]').evaluate(option=>option.disabled),true);
  for(const id of ['pending','legacy'])assert.equal(await page.getByRole('combobox',{name:/^结束边界/}).locator(`option[value="${id}"]`).evaluate(option=>option.disabled),true);
  await page.getByRole('combobox',{name:/^结束边界/}).selectOption('end');await page.getByRole('button',{name:'生成隔离恢复候选',exact:true}).click();await page.getByRole('heading',{name:'候选完整，等待安装核验',exact:true}).waitFor();
  await page.getByText('单调计时证据 · 已确定 2 条 · 未知 0 条',{exact:true}).waitFor();
  await page.getByRole('button',{name:'授权安装已核对的候选状态',exact:true}).click();await page.getByRole('button',{name:'查询原恢复操作',exact:true}).waitFor();assert.equal(prepareCount,1);assert.equal(installCount,1);
  await page.reload();await page.locator('summary').click();await page.getByRole('button',{name:'查询原恢复操作',exact:true}).click();await page.getByRole('button',{name:'使用原安装号完成装载',exact:true}).waitFor();assert.equal(prepareCount,1);assert.equal(installCount,1);assert.equal(queryCount,1);
  await page.getByRole('button',{name:'使用原安装号完成装载',exact:true}).click();await page.getByRole('heading',{name:'安装完成位置已持久确认',exact:true}).waitFor();assert.equal(installCount,2);assert.equal(await page.getByRole('button',{name:'查询原恢复操作',exact:true}).count(),0);
  await page.getByText('安装追平至位置 9007199254740995，包含固定终点后的 2 条完整观测。',{exact:true}).waitFor();
  await page.screenshot({path:path.join(root,'.build/auxiliary-four-items/observation-recovery-browser.png')});assert.deepEqual(errors,[]);
  console.log('PASS: formal recovery panel rejects cross-clock, unsealed and mixed-policy pairs; exact >2^53 positions and mono report counts; explicit prepare/install; lost response survives refresh without automatic resend; original installation query and same-ID handoff; completion awaits durable/runtime confirmation (controlled API).');
 }finally{await browser?.close();if(server)await new Promise(resolve=>server.httpServer.close(resolve));fs.rmSync(temporary,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exit(1);});
