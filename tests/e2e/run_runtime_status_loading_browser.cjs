#!/usr/bin/env node
const assert=require('node:assert/strict');
const fs=require('node:fs'),path=require('node:path'),http=require('node:http'),os=require('node:os');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require('playwright');
const root=path.resolve(__dirname,'../..');
(async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'runtime-status-loading-'));let server,browser;
 try{
  fs.writeFileSync(path.join(dir,'entry.jsx'),`
import React from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import {RuntimeStatus} from ${JSON.stringify(path.join(root,'web/features/forwarding/RuntimeStatus.jsx'))};
function App(){const [config,setConfig]=React.useState(null);return <><div id="config">{config?.revisionId||'none'}</div><RuntimeStatus projectId="p" activeRevisionId="r" visible={true} onPublishedConfiguration={setConfig}/></>}
createRoot(document.getElementById('root')).render(<App/>);
`);
  await build({entryPoints:[path.join(dir,'entry.jsx')],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',logLevel:'silent'});
  server=http.createServer((req,res)=>{if(req.url==='/app.js'){res.setHeader('content-type','application/javascript');res.end(fs.readFileSync(path.join(dir,'app.js')));}else res.end('<div id="root"></div><script src="/app.js"></script>');});
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const config=revisionId=>({schemaVersion:1,projectId:'p',revisionId,revisionRowVersion:'1',configurationRowVersion:'1',contentSha256:'a'.repeat(64),configuration:{schemaVersion:2,projectId:'p',destinations:[],mappings:[],iec104Ranges:[]}});
  for(const scenario of ['slow-runtime','different-revision','late-config']){
   const page=await browser.newPage();let release;const gate=new Promise(resolve=>{release=resolve;});
   await page.route('**/api/v1/forwarding/**',async route=>{
    const isRuntime=new URL(route.request().url()).pathname.endsWith('/runtime');
    if(scenario==='late-config'&&!isRuntime || scenario!=='late-config'&&isRuntime)await gate;
    try{if(isRuntime&&scenario==='late-config')await route.fulfill({status:403,json:{message:'撤权'}});
    else await route.fulfill({json:isRuntime?{schemaVersion:1,projectId:'p',revisionId:'r',nodes:[]}:config(scenario==='different-revision'?'old':'r')});}catch{}
   });
   await page.goto(`http://127.0.0.1:${server.address().port}/`);
   if(scenario==='slow-runtime')await page.locator('#config').getByText('r',{exact:true}).waitFor();
   if(scenario==='late-config')await page.getByRole('alert').waitFor();
   if(scenario==='different-revision')await page.waitForTimeout(150);
   if(scenario!=='slow-runtime')assert.equal(await page.locator('#config').textContent(),'none',`${scenario} must not expose the configuration`);
   release();
   if(scenario==='slow-runtime')await page.waitForTimeout(100);
   else await page.waitForTimeout(200);
   if(scenario!=='slow-runtime')assert.equal(await page.locator('#config').textContent(),'none',`${scenario} must not expose a late or wrong revision`);
   await page.close();
  }
  console.log('PASS published configuration loads independently; revision mismatch and late response after revocation remain hidden');
 }finally{await browser?.close();if(server?.listening)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
