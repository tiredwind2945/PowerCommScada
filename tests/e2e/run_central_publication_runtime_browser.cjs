#!/usr/bin/env node
// Exercise the real controller with an isolated publication API fixture.
const assert=require('node:assert/strict'),fs=require('node:fs'),os=require('node:os'),path=require('node:path'),http=require('node:http');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require('playwright');
(async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'central-publication-runtime-'));let browser,server;
 try {
  await build({entryPoints:[path.join(__dirname,'fixtures/one-click-publication.jsx')],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',loader:{'.html':'text'},logLevel:'silent'});
  server=http.createServer((req,res)=>{if(req.url==='/app.js'||req.url==='/app.css'){res.setHeader('Content-Type',req.url.endsWith('js')?'application/javascript':'text/css');res.end(fs.readFileSync(path.join(dir,req.url)));return;}res.setHeader('Content-Type','text/html');res.end('<meta charset="utf-8"><link rel="stylesheet" href="/app.css"><pre id="fixture-result"></pre><main id="fixture"></main><script src="/app.js"></script>');});
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const origin=`http://127.0.0.1:${server.address().port}`, errors=[];
  async function run(mode,{cached,expected}={}){
   const context=await browser.newContext(),page=await context.newPage();page.on('pageerror',e=>errors.push(e.message));
   page.setDefaultTimeout(6000);console.log('Checking',mode);
   if(cached) await page.addInitScript(({mode,cached})=>sessionStorage.setItem(`powercomm-publication:fixture-user-${mode}:fixture`,JSON.stringify(cached)),{mode,cached});
   await page.goto(`${origin}/?case=${mode}`);
   if(['central-click','central-race','forward-click','auxiliary-click','auxiliary-race','auxiliary-guard'].includes(mode)){await page.locator('#engineering-setup-root button').waitFor();await page.locator('#engineering-setup-root button').click();}
   else await page.waitForFunction(()=>JSON.parse(document.querySelector('#fixture-result').textContent).phase==='completed');
   if(mode==='auxiliary-guard'){await page.getByRole('button',{name:'允许进入实时数据'}).waitFor();assert.equal(JSON.parse(await page.locator('#fixture-result').innerText()).navigation,'');const held=await page.evaluate(mode=>JSON.parse(localStorage.getItem(`powercomm-publication:fixture-user-${mode}:fixture`)),mode);assert.equal(held.autoRuntime,true,'a rejected route must not consume the publication intent');await page.getByRole('button',{name:'允许进入实时数据'}).click();}
   if(expected) try {await page.waitForFunction(()=>JSON.parse(document.querySelector('#fixture-result').textContent).navigation==='/ops');}catch(error){console.error('State',await page.locator('#fixture-result').innerText(),'Errors',errors,'Status',await page.locator('#publication-flow-status').textContent());throw error;}
   else {await page.waitForTimeout(300);assert.equal(JSON.parse(await page.locator('#fixture-result').innerText()).navigation,'');}
   const result=JSON.parse(await page.locator('#fixture-result').innerText());
   if(['central-click','central-race','forward-click','auxiliary-click','auxiliary-race','auxiliary-guard'].includes(mode))assert.equal(result.dispatched,1);
   else assert.equal(result.dispatched,0,'restoring completion must never dispatch again');
   if(mode==='forward-click')assert.equal(result.mappingReviewRequested,false,'one-click publication must not scan every point for the optional mapping browser');
   if(expected){const stored=await page.evaluate(mode=>JSON.parse(localStorage.getItem(`powercomm-publication:fixture-user-${mode}:fixture`)),mode);assert.equal(stored.autoRuntime,false,'navigation consumes the one-shot intent');}
   await context.close();
  }
  const saved={publicationId:'publish-fixture',revisionId:'draft-fixture',nodeId:'node-fixture',dispatchAttempted:true,autoRuntime:true};
  await run('auxiliary-guard',{expected:true});
  await run('auxiliary-race',{expected:true});
  await run('auxiliary-click',{expected:true});
  await run('central-click',{expected:true});
  await run('forward-click',{expected:true});
  await run('central-race',{expected:true});
  await run('central-resume',{cached:saved,expected:true});
  await run('central-resume-no-intent',{cached:{...saved,autoRuntime:false},expected:false});
  await run('central-resume-wrong-node',{cached:{...saved,nodeId:'other-node'},expected:false});
  await run('central-resume-stale',{cached:saved,expected:false});
  assert.deepEqual(errors,[]);console.log('PASS central publication navigates after confirmed completion; remount restores only matching intent and never repeats dispatch');
 } finally {await browser?.close();if(server)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(e=>{console.error(e);process.exitCode=1;});
