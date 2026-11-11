#!/usr/bin/env node
// Isolated browser verification of publication completion and recovered journals.
const assert=require('node:assert/strict');
const fs=require('node:fs'),os=require('node:os'),path=require('node:path'),http=require('node:http');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require('playwright');
const root=path.resolve(__dirname,'../..');
(async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'partition-auto-runtime-'));let server,browser;
 try{
  const entry=path.join(dir,'entry.jsx');
  fs.writeFileSync(entry,`import React,{useState} from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import {PartitionPublicationEditor} from ${JSON.stringify(path.join(root,'web/features/publication/PartitionPublicationEditor.jsx'))};
function App(){const [request,setRequest]=useState(0),[pending,setPending]=useState(false),[result,setResult]=useState('');return <><button onClick={()=>setRequest(x=>x+1)}>发布</button><button onClick={()=>window.fixtureReady=true}>完成分区</button><output id="pending">{String(pending)}</output><output id="result">{result}</output><PartitionPublicationEditor context={{business:'forward',projectId:'project',revisionId:'draft',publishRequest:request,onPendingChange:setPending,onCommitted:(batch,options)=>setResult(batch.status+':'+options.autoEnter),onReturn:()=>{{}},onRuntime:()=>{{}}}}/></>};createRoot(document.getElementById('root')).render(<App/>);`);
  const mock=`export function createBundlePublicationWorkflow(c,{onProgress}){let journal=location.search?{batchId:'batch',batch:{status:'ready',runtimeReady:true}}:JSON.parse(sessionStorage.getItem('fixture-journal')||'null');const make=ready=>({projectId:'project',revisionId:'draft',batchId:'batch',status:ready?'ready':'applying',runtimeReady:ready,nodes:[{inputCount:'1',taskStatus:ready?'completed':'activating'}]});return {get journal(){return journal},async publish(_revision,_signal,options){const batch=make(false);journal={batchId:'batch',batch,autoRuntime:options.autoRuntime};sessionStorage.setItem('fixture-journal',JSON.stringify(journal));onProgress(journal);return batch},async check(){const batch=make(!!location.search||!!window.fixtureReady);journal={...journal,batchId:'batch',batch};onProgress(journal);return batch},finish(){if(!journal?.batch?.runtimeReady)throw Error('not ready');journal=null;sessionStorage.removeItem('fixture-journal');onProgress(null);window.fixtureFinished=true}}}`;
  await build({entryPoints:[entry],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',plugins:[{name:'fake-workflow',setup(b){b.onResolve({filter:/bundle-workflow\.mjs$/},()=>({path:'mock',namespace:'mock'}));b.onLoad({filter:/.*/,namespace:'mock'},()=>({contents:mock,loader:'js'}));}}],logLevel:'silent'});
  server=http.createServer((req,res)=>{if(req.url==='/app.js'){res.setHeader('content-type','application/javascript');res.end(fs.readFileSync(path.join(dir,'app.js')));}else{res.setHeader('content-type','text/html');res.end('<div id="root"></div><script src="/app.js"></script>');}});
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const page=await browser.newPage(),url=`http://127.0.0.1:${server.address().port}/`,errors=[];page.on('pageerror',e=>errors.push(e.message));
  await page.goto(url);await page.getByRole('button',{name:'发布',exact:true}).click();
  await page.locator('#partition-publication-status[data-status="applying"]').waitFor();
  assert.equal(await page.locator('#result').innerText(),'');assert.equal(await page.locator('#pending').innerText(),'true');
  await page.reload();await page.locator('#partition-publication-status[data-status="applying"]').waitFor();
  await page.getByRole('button',{name:'完成分区'}).click();await page.getByText('ready:true',{exact:true}).waitFor({timeout:10000});
  assert.equal(await page.locator('#pending').innerText(),'false');assert.equal(await page.evaluate(()=>window.fixtureFinished),true);
  await page.goto(url+'?restored=1');await page.getByText('ready:false',{exact:true}).waitFor();
  assert.equal(await page.evaluate(()=>!!window.fixtureFinished),false,'restored ready journal remains available for explicit review');
  assert.deepEqual(errors,[]);console.log('PASS explicit publication enters runtime only after ready; restored completion does not redirect');
 }finally{await browser?.close();if(server)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
