#!/usr/bin/env node
// Isolated browser test of large saved mapping review; no real services.
const assert=require('node:assert/strict');
const fs=require('node:fs'),path=require('node:path'),http=require('node:http'),os=require('node:os');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require(require.resolve('playwright',{paths:[__dirname]}));
const root=path.resolve(__dirname,'../..');
(async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'mapping-review-'));let server,browser;
 try{
  fs.writeFileSync(path.join(dir,'entry.js'),`import {renderMappingReview,mappingCsv} from ${JSON.stringify(path.join(root,'web/features/forwarding/forward-mapping-review.mjs'))};
const points=Array.from({length:10000},(_,i)=>({id:'p'+i,name:'点'+i,type:i%2?'analog':'single_point',unit:i%2?'':'V',sourceStatus:'active',inputs:[{channelId:'c',enabled:true,ioa:i+1,typeId:13}]}));
const mappings=points.map((p,i)=>({mappingId:'m'+i,sourcePointId:p.id,destinationId:'d',enabled:true,iec104Address:{ioa:i+16385,typeId:13},operation:'direct',scale:1,offset:0}));
const review={projectId:'p',revisionId:'r',revisionRowVersion:'2',points,channels:[{id:'c',enabled:true,settings:{remoteAddress:'192.0.2.1',port:2404,commonAddress:1}}],configuration:{destinations:[{destinationId:'d',name:'目标',protocol:'iec104Server',enabled:true,iec104Server:{listenAddress:'127.0.0.1',port:2404,commonAddress:1},sendPolicy:{mode:'change'}}],mappings},comparisonAvailable:true};
renderMappingReview(document.getElementById('review'),review);window.csv=mappingCsv(review);`);
  await build({entryPoints:[path.join(dir,'entry.js')],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',logLevel:'silent'});
  server=http.createServer((req,res)=>{if(req.url==='/app.js'){res.setHeader('content-type','application/javascript');res.end(fs.readFileSync(path.join(dir,'app.js')));}else res.end('<div id="review"></div><script src="/app.js"></script>');});
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const page=await browser.newPage();await page.goto(`http://127.0.0.1:${server.address().port}/`);
  await page.getByText(/5000 个遥测点未填写单位/).waitFor();
  assert.equal(await page.locator('tbody tr').count(),100);
  assert.deepEqual(await page.locator('thead th').allTextContents().then(xs=>xs.slice(1,3)),['采集地址 / 公共地址 / IOA / 类型','接收端索引 / 地址']);
  await page.getByRole('button',{name:'下一页'}).click();assert.match(await page.locator('tbody tr').first().innerText(),/点100/);
  await page.getByRole('searchbox',{name:'搜索完整映射'}).fill('点9999');assert.equal(await page.locator('tbody tr').count(),1);assert.match(await page.locator('tbody').innerText(),/点9999/);
  assert.match(await page.evaluate(()=>window.csv),/点0/);assert.match(await page.evaluate(()=>window.csv),/点9999/);
  await page.getByRole('searchbox',{name:'搜索完整映射'}).fill('不存在');assert.match(await page.locator('tbody').innerText(),/没有匹配/);assert.ok(await page.getByRole('button',{name:'下一页'}).isDisabled());
  console.log('PASS: 10000 mappings, bounded DOM, paging, complete search and CSV, unit warning');
 }finally{await browser?.close();if(server)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
