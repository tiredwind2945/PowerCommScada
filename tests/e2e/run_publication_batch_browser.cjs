/* Shipped component with controlled transport failures. This verifies refresh
 * and original-request behavior; it is not a real database publication test. */
const {chromium}=require('playwright'),assert=require('node:assert/strict');
const fs=require('node:fs'),path=require('node:path'),os=require('node:os');
(async()=>{
 const root=path.resolve(__dirname,'../..'),web=process.env.POWERCOMM_TEST_WEB_ROOT||path.join(root,'web'),output=process.env.POWERCOMM_TEST_OUTPUT||path.join(root,'.build/auxiliary-four-items'),temporary=fs.mkdtempSync(path.join(os.tmpdir(),'publication-batch-browser-'));let server,browser;
 try{
  const {build,preview}=await import(path.join(web,'node_modules/vite/dist/node/index.js'));
  const react=(await import(path.join(web,'node_modules/@vitejs/plugin-react/dist/index.js'))).default;
  fs.mkdirSync(output,{recursive:true});
  fs.writeFileSync(path.join(temporary,'index.html'),'<div id="root"></div><script type="module" src="/main.jsx"></script>');
  fs.writeFileSync(path.join(temporary,'main.jsx'),`import React from 'react';import {createRoot} from 'react-dom/client';import {PublicationBatchEditor} from ${JSON.stringify(path.join(web,'features/publication/PublicationBatchEditor.jsx'))};createRoot(document.getElementById('root')).render(<PublicationBatchEditor context={{visible:true,actorUserId:'publisher',projectId:'project',revisionId:'draft',csrfToken:'csrf'}}/>);`);
  await build({root:temporary,configFile:false,plugins:[react()],resolve:{alias:[{find:/^react$/,replacement:path.join(web,'node_modules/react/index.js')},{find:/^react-dom$/,replacement:path.join(web,'node_modules/react-dom/index.js')},{find:/^react\/jsx-runtime$/,replacement:path.join(web,'node_modules/react/jsx-runtime.js')},{find:/^react-dom\/client$/,replacement:path.join(web,'node_modules/react-dom/client.js')},{find:/^react\/jsx-dev-runtime$/,replacement:path.join(web,'node_modules/react/jsx-dev-runtime.js')}]},build:{outDir:path.join(temporary,'dist'),emptyOutDir:true}});
  server=await preview({root:temporary,configFile:false,build:{outDir:path.join(temporary,'dist')},preview:{host:'127.0.0.1',port:0}});const url=`http://127.0.0.1:${server.httpServer.address().port}`;
  browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});const page=await browser.newPage({viewport:{width:1400,height:1000}}),errors=[];page.on('pageerror',error=>errors.push(error.message));
  const sha='a'.repeat(64),source={schemaVersion:1,projectId:'project',revisionId:'draft',projectRowVersion:'2',revisionRowVersion:'7',nodes:['one','two'].map(nodeId=>({nodeId,artifactRowVersion:'1',modelSha256:sha,inputCount:'1',derived:false}))};
  let current,originalCreate,originalDispatch,posts=0,reads=0,wrongReceipt=true,denied=false;
  await page.route('**/api/v1/publication-batches**',async route=>{
   const request=route.request(),pathname=new URL(request.url()).pathname;
   if(request.method()==='GET'){
    ++reads;if(pathname.endsWith('/sources'))return route.fulfill({json:source});
    if(pathname.endsWith('/operations')){assert.equal(new URL(request.url()).searchParams.get('operationId'),originalDispatch.operationId);return route.fulfill({json:{...current,operationReceipt:true,queriedOperationId:wrongReceipt?'unrelated':originalDispatch.operationId}});}
    if(denied)return route.fulfill({status:403,json:{error:{code:'FORBIDDEN',message:'revoked'}}});return route.fulfill({json:current});
   }
   ++posts;const body=request.postDataJSON();assert.equal(request.headers()['x-csrf-token'],'csrf');
   if(pathname.endsWith('/dispatch')){
    originalDispatch=body;assert.equal(body.batchId,originalCreate.batchId);current={...current,rowVersion:'2',status:'ready',runtimeReady:true,dataSummary:{schemaVersion:1,configurationApplied:true,state:'partial',inputCount:'2',availableCount:'1',unavailableCount:'1'},nodes:current.nodes.map(node=>({...node,taskStatus:'completed'}))};return route.abort('connectionreset');
   }
   originalCreate=body;current={schemaVersion:1,projectId:'project',revisionId:'draft',batchId:body.batchId,operationId:body.operationId,requestSha256:sha,rowVersion:'1',sourceRowVersion:'7',projectRowVersion:'2',status:'pending_authorization',runtimeReady:false,nodes:source.nodes.map(node=>({...node,publicationId:'publication-'+node.nodeId,taskRowVersion:'1',rowVersion:'1',taskStatus:'pending_authorization',appliedProof:null,readyProof:null}))};return route.fulfill({status:201,json:current});
  });
  await page.goto(url);await page.locator('#publication-batch-id').fill('batch');await page.locator('#publication-batch-load').click();await page.locator('#publication-batch-create').click();await page.locator('#publication-batch-status').waitFor();
  await page.locator('#publication-batch-dispatch').click();await page.getByText('操作结果未知。请查询原批次或原操作回执；不会自动重复派发。',{exact:true}).waitFor();assert.equal(posts,2);const readsBeforeRefresh=reads;
  await page.reload();assert.equal(await page.locator('#publication-batch-id').inputValue(),'batch');assert.equal(await page.locator('#publication-batch-operation').textContent(),originalDispatch.operationId);assert.equal(await page.locator('#publication-batch-create').isDisabled(),true);assert.equal(posts,2);assert.equal(reads,readsBeforeRefresh,'refresh restores a reference without even automatically querying');
  await page.locator('#publication-batch-operation-check').click();await page.getByText('原操作回执无效。',{exact:true}).waitFor();assert.equal(await page.locator('#publication-batch-create').isDisabled(),true);assert.equal(posts,2);
  wrongReceipt=false;await page.locator('#publication-batch-operation-check').click();await page.locator('#publication-batch-status[data-runtime-ready="true"]').waitFor();assert.equal(posts,2);assert.deepEqual(errors,[]);
  const sizes=[];for(const width of [1366,390]){await page.setViewportSize({width,height:900});await page.getByText('配置已应用 · 数据部分可用 · 暂不可用 1 / 2',{exact:true}).waitFor();await page.screenshot({path:path.join(output,`publication-partial-${width}.png`),fullPage:true});sizes.push({width,configurationApplied:true,partial:true});}
  current.dataSummary={...current.dataSummary,state:'complete',availableCount:'2',unavailableCount:'0'};await page.getByText('配置已应用 · 数据全部可用 · 暂不可用 0 / 2',{exact:true}).waitFor();assert.equal(posts,2);assert.deepEqual(errors,[]);
  denied=true;await page.getByText('授权已变化，已清除批次数据状态。',{exact:true}).waitFor();assert.equal(await page.locator('#publication-batch-status').count(),0);assert.equal(posts,2);
  fs.writeFileSync(path.join(output,'result.json'),JSON.stringify({passed:true,controlledTransport:true,realDatabase:false,posts,sizes,recoveryReadOnly:true,automaticRecoveryRefresh:true,revocationClears:true},null,2));
  console.log('PASS: shipped batch UI preserves the original frozen request after status-0 loss and refresh; no automatic reads/writes; mismatched operation receipt cannot unlock; explicit same-operation proof + current batch settles without a second dispatch (controlled API).');
 }finally{await browser?.close();if(server)await new Promise(resolve=>server.httpServer.close(resolve));fs.rmSync(temporary,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exit(1);});
