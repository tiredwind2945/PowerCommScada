#!/usr/bin/env node
// Six isolated browser pages exercise the real data workspace with a point-set fixture.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),http=require('node:http'),os=require('node:os');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require(require.resolve('playwright',{paths:[__dirname]}));
const root=path.resolve(__dirname,'../..');
(async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'calculated-full-page-'));let server,browser;
 try{
  fs.writeFileSync(path.join(dir,'entry.jsx'),`import React from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import {DataBrowser} from ${JSON.stringify(path.join(root,'web/features/data/DataBrowser.jsx'))};
import ${JSON.stringify(path.join(root,'web/app/central-theme.css'))};
createRoot(document.getElementById('root')).render(<DataBrowser context={{business:'central',mode:'realtime',visible:true,singleProject:true,actorUserId:'fixture',projectId:'p',projectName:'项目',onSessionExpired:()=>{{}}}}/>);`);
  await build({entryPoints:[path.join(dir,'entry.jsx')],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',loader:{'.svg':'text','.png':'dataurl','.html':'text'},define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},logLevel:'silent'});
  server=http.createServer((req,res)=>{if(req.url==='/app.css'){res.setHeader('content-type','text/css');res.end(fs.readFileSync(path.join(dir,'app.css')));}else if(req.url==='/app.js'){res.setHeader('content-type','application/javascript');res.end(fs.readFileSync(path.join(dir,'app.js')));}else{res.setHeader('content-type','text/html');res.end('<link rel="stylesheet" href="/app.css"><div class="pc-app-shell"><main class="pc-workspace-main"><div id="root"></div></main></div><script src="/app.js"></script>');}});
  await new Promise((resolve,reject)=>server.once('error',reject).listen(0,'127.0.0.1',resolve));
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const pages=[],errors=[];
  const points=Array.from({length:100},(_,i)=>({pointId:`p-${String(i).padStart(3,'0')}`,name:`计算点${i}`,unit:'',valueKind:'analog',metadataRevisionId:'r',metadataUnavailable:false,sourceStatus:'calculated',sources:[],canReadRealtime:true,canReadHistory:false,historySources:[],historyRecording:'unsupported'}));
  for(let i=0;i<6;i++){
   const page=await browser.newPage({viewport:{width:1366,height:768}});pages.push(page);page.on('pageerror',error=>errors.push(error.message));
   await page.addInitScript(()=>{window.testSockets=[];window.WebSocket=class{constructor(url){this.url=url;this.handlers={};window.testSockets.push(this);}addEventListener(name,fn){(this.handlers[name]||=[]).push(fn);}close(){this.closed=true;}emit(name,event){for(const fn of this.handlers[name]||[])fn(event);}};});
   await page.route('**/api/**',route=>{const url=new URL(route.request().url()),q=url.searchParams;
    if(url.pathname==='/api/v1/runtime/catalog/projects')return route.fulfill({json:{schemaVersion:1,purpose:'realtime',projects:[{projectId:'p',name:'项目',status:'active',activeRevisionId:'r'}],nextAfterProjectId:null}});
    if(url.pathname==='/api/v1/runtime/catalog/channels')return route.fulfill({json:{schemaVersion:1,purpose:'realtime',projectId:'p',activeRevisionId:'r',channels:[],nextAfterChannelKey:null}});
    if(url.pathname==='/api/v1/runtime/catalog/points')return route.fulfill({json:{schemaVersion:1,purpose:'realtime',projectId:'p',activeRevisionId:'r',indexFingerprint:'a'.repeat(64),points:q.get('indexOnly')==='1'?points.map(({pointId})=>({pointId})):points,nextAfterPointId:null}});
    if(url.pathname==='/api/v1/forwarding/runtime')return route.fulfill({json:{schemaVersion:1,projectId:'p',revisionId:'r',nodes:[]}});
    if(url.pathname==='/api/v1/forwarding/published')return route.fulfill({json:{schemaVersion:1,projectId:'p',revisionId:'r',revisionRowVersion:'1',configurationRowVersion:'0',contentSha256:'a'.repeat(64),configuration:{schemaVersion:2,projectId:'p',destinations:[],mappings:[],iec104Ranges:[]}}});
    return route.fulfill({status:404,json:{message:'fixture'}});
   });
  }
  await Promise.all(pages.map(page=>page.goto(`http://127.0.0.1:${server.address().port}/`)));
  await Promise.all(pages.map(page=>page.waitForFunction(()=>window.testSockets.filter(s=>!s.closed).length===1&&document.querySelectorAll('.pc-central-point-table tbody tr[tabindex]').length===100)));
  for(const page of pages){const data=await page.evaluate(()=>({urls:window.testSockets.filter(s=>!s.closed).map(s=>s.url),rows:document.querySelectorAll('.pc-central-point-table tbody tr[tabindex]').length}));assert.equal(data.rows,100);assert.equal(data.urls.length,1);assert.equal(JSON.parse(new URL(data.urls[0]).searchParams.get('pointIds')).length,100);}
  await Promise.all(pages.map(page=>page.evaluate(()=>{const socket=window.testSockets.find(s=>!s.closed),ids=JSON.parse(new URL(socket.url).searchParams.get('pointIds'));const value=pointId=>({schemaVersion:1,sourceKind:'calculated',projectId:'p',configRevision:'r',pointId,definitionSha256:'a'.repeat(64),executionId:'execution',sequence:'1',availability:'current',value:{kind:'float64',value:pointId==='p-099'?42:1},quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:null},sourceTime:null,calculatedAt:{seconds:'1',nanos:0},errorCode:''});socket.emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'CalculatedPoints',states:{schemaVersion:1,projectId:'p',points:ids.map(pointId=>({pointId,point:value(pointId)}))}})});}))); 
  await Promise.all(pages.map(page=>page.waitForFunction(()=>document.querySelector('tr[aria-label^="计算点99，"]')?.getAttribute('aria-label')==='计算点99，当前有效')));
  for(const page of pages){const prior=await page.evaluate(()=>window.testSockets.length),viewport=page.locator('.pc-central-point-table');await viewport.evaluate(el=>{el.scrollTop=el.scrollHeight;});assert.match(await page.locator('tr[aria-label^="计算点99，"]').innerText(),/42/);assert.equal(await page.evaluate(()=>window.testSockets.length),prior);}
  assert.deepEqual(errors,[]);console.log('PASS six pages, 600 calculated points, six sockets, offscreen updates and scrolling');
 }finally{await browser?.close();if(server?.listening)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
