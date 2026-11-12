#!/usr/bin/env node
// Isolated real DataBrowser: authorized source-order pagination and scoped overview.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),http=require('node:http'),os=require('node:os');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require(require.resolve('playwright',{paths:[__dirname]}));
const root=path.resolve(__dirname,'../..');
(async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'central-point-pages-'));let server,browser;
 try {
  fs.writeFileSync(path.join(dir,'entry.jsx'),`import React from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import {DataBrowser} from ${JSON.stringify(path.join(root,'web/features/data/DataBrowser.jsx'))};
createRoot(document.getElementById('root')).render(<DataBrowser context={{business:'central',mode:'realtime',visible:true,singleProject:true,actorUserId:'fixture',projectId:'p',projectName:'项目',onSessionExpired:()=>{}}}/>);`);
  await build({entryPoints:[path.join(dir,'entry.jsx')],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',loader:{'.svg':'text','.png':'dataurl','.html':'text'},define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},logLevel:'silent'});
  server=http.createServer((req,res)=>{if(req.url==='/host.css'){res.setHeader('content-type','text/css');res.end(fs.readFileSync(path.join(root,'web/hosts/scada/scada.css')));}else if(req.url==='/app.css'){res.setHeader('content-type','text/css');res.end(fs.readFileSync(path.join(dir,'app.css')));}else if(req.url==='/app.js'){res.setHeader('content-type','application/javascript');res.end(fs.readFileSync(path.join(dir,'app.js')));}else {res.setHeader('content-type','text/html');res.end('<link rel="stylesheet" href="/app.css"><link rel="stylesheet" href="/host.css"><div class="scada-workspace"><div id="root"></div></div><script src="/app.js"></script>');}});
  await new Promise((resolve,reject)=>server.once('error',reject).listen(0,'127.0.0.1',resolve));browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const page=await browser.newPage(),requests=[],errors=[];let fingerprint='a'.repeat(64);page.on('pageerror',error=>errors.push(error.message));
  const key=(node,channel)=>Buffer.from(JSON.stringify([node,channel])).toString('base64url');
  const channels=[{channelKey:key('node','a'),nodeId:'node',channelId:'a',name:'通道 a',archived:false}];
  const points=Array.from({length:225},(_,i)=>({pointId:`p-${String(i).padStart(3,'0')}`,name:`点${i}`,unit:'',valueKind:'single_point',metadataRevisionId:'r',metadataUnavailable:false,sourceStatus:'active',sources:[{nodeId:'node',channelId:'a',bindingId:`b-${i}`,enabled:true}],canReadRealtime:false,canReadHistory:false,historySources:[],historyRecording:'unsupported'}));
  await page.route('**/api/**',async route=>{
   const url=new URL(route.request().url()),fields=url.searchParams;requests.push(url.pathname+'?'+fields);
   if(url.pathname==='/api/v1/runtime/catalog/projects')return route.fulfill({json:{schemaVersion:1,purpose:'realtime',projects:[{projectId:'p',name:'项目',status:'active',activeRevisionId:'r'}],nextAfterProjectId:null}});
   if(url.pathname==='/api/v1/runtime/catalog/channels')return route.fulfill({json:{schemaVersion:1,purpose:'realtime',projectId:'p',activeRevisionId:'r',channels,nextAfterChannelKey:null}});
   if(url.pathname==='/api/v1/runtime/catalog/points'){
    if(fields.get('q')==='点1')await new Promise(resolve=>setTimeout(resolve,800));
    let selected=points.filter(point=>(!fields.get('q')||point.name.includes(fields.get('q')))&&(!fields.get('pointKind')||fields.get('pointKind')==='signal'));
    if(fields.get('afterPointId'))selected=selected.slice(selected.findIndex(p=>p.pointId===fields.get('afterPointId'))+1);
    const limit=Number(fields.get('limit')||100),rows=selected.slice(0,limit);return route.fulfill({json:{schemaVersion:1,purpose:'realtime',projectId:'p',activeRevisionId:'r',indexFingerprint:fingerprint,points:fields.get('indexOnly')==='1'?rows.map(({pointId})=>({pointId})):rows,nextAfterPointId:selected.length>limit?rows.at(-1).pointId:null}}).catch(()=>{});
   }
   return route.fulfill({status:404,json:{message:'not in fixture'}});
  });
  await page.goto(`http://127.0.0.1:${server.address().port}/`);
  await page.getByText('第 1 页 / 共 3 页 · 225 点',{exact:true}).waitFor();
  const overview=page.getByRole('region',{name:'点位总览'});assert.match(await overview.innerText(),/当前筛选点位\s*225/);assert.match(await overview.innerText(),/当前页遥信\s*100/);
  const overviewItems=overview.locator('#central-point-overview > div');assert.equal(await overviewItems.count(),6);assert.equal(await overviewItems.locator('small').count(),0,'overview retains only the label and value rows');assert.doesNotMatch(await overview.innerText(),/统计范围见各项说明|含预加载行，仅统计当前渲染范围/);
  const viewport=page.getByLabel('连续点位列表');assert.equal(await page.getByRole('row',{name:/点0，/}).evaluate(row=>row.getBoundingClientRect().height),52,'virtual row geometry must match its index');await viewport.evaluate(element=>{element.scrollTop=element.scrollHeight;});await page.getByRole('button',{name:'点99',exact:true}).waitFor();assert.ok((await page.getByRole('button',{name:'点99',exact:true}).boundingBox()),'last virtualized row renders after scrolling to the bottom');await viewport.evaluate(element=>{element.scrollTop=0;});
  await overview.getByRole('button',{name:'总览'}).click();assert.equal(await page.locator('#central-point-overview').isVisible(),false);await overview.getByRole('button',{name:'总览'}).click();
  await page.getByLabel('跳转页码').fill('3');await page.getByRole('button',{name:'跳转',exact:true}).click();await page.getByRole('button',{name:'点200',exact:true}).waitFor();
  assert.equal((await page.getByRole('row',{name:/点200/}).locator('td').first().innerText()).trim(),'201');await page.getByText('第 3 页 / 共 3 页 · 225 点',{exact:true}).waitFor();
  const mark=requests.length;await page.getByRole('button',{name:'重新同步'}).click();await page.getByText('第 1 页 / 共 3 页 · 225 点',{exact:true}).waitFor();assert.equal(requests.slice(mark).some(s=>s.includes('indexOnly=1')),false);
  fingerprint='b'.repeat(64);const changed=requests.length;await page.getByRole('button',{name:'重新同步'}).click();await page.getByText('第 1 页 / 共 3 页 · 225 点',{exact:true}).waitFor();assert.ok(requests.slice(changed).some(s=>s.includes('indexOnly=1')));
  const filters=page.locator('.pc-central-realtime .oc-filters'),search=page.getByLabel('搜索点名');
  assert.equal(await filters.getByRole('button',{name:'搜索',exact:true}).count(),0);assert.equal(await page.locator('.oc-list-head h2').count(),0);assert.equal(await page.locator('.oc-list-head span').count(),0);assert.equal(await page.getByRole('columnheader',{name:'单位',exact:true}).count(),0);
  const geometry=await search.evaluate(input=>{const label=input.closest('label'),icon=label.querySelector('svg'),a=input.getBoundingClientRect(),b=icon.getBoundingClientRect(),c=label.getBoundingClientRect();return {display:getComputedStyle(label).display,margin:getComputedStyle(label).margin,inside:a.top>=c.top&&a.bottom<=c.bottom&&b.top>=c.top&&b.bottom<=c.bottom,aligned:Math.abs((a.top+a.bottom-b.top-b.bottom)/2)<2};});assert.deepEqual(geometry,{display:'flex',margin:'0px',inside:true,aligned:true});
  await viewport.evaluate(el=>{el.scrollTop=el.scrollHeight/2;el.scrollLeft=60;});await page.waitForTimeout(100);const sticky=await viewport.evaluate(el=>{const header=el.querySelector('thead th'),box=el.getBoundingClientRect(),head=header.getBoundingClientRect();return {position:getComputedStyle(header).position,offset:head.top-box.top,scrolled:el.scrollTop,scrollLeft:el.scrollLeft};});assert.equal(sticky.position,'sticky');assert.ok(sticky.scrolled>0);assert.ok(sticky.offset>=0&&sticky.offset<3,JSON.stringify(sticky));
  const firstSearch=page.waitForRequest(req=>new URL(req.url()).searchParams.get('q')==='点1');await search.fill('点1');await firstSearch;await search.fill('点20');await page.getByText('第 1 页 / 共 1 页 · 11 点',{exact:true}).waitFor();await page.waitForTimeout(900);assert.equal(await page.getByRole('button',{name:'点20',exact:true}).count(),1);assert.equal(await page.getByRole('button',{name:'点1',exact:true}).count(),0,'older delayed response must not replace latest search');
  await search.fill('点2');await page.getByLabel('筛选采集通道').selectOption(channels[0].channelKey);await page.getByText('第 1 页 / 共 1 页 · 36 点',{exact:true}).waitFor();assert.equal(await page.getByLabel('筛选采集通道').inputValue(),channels[0].channelKey);assert.equal(await search.inputValue(),'点2');
  await search.fill('');await page.getByText('第 1 页 / 共 3 页 · 225 点',{exact:true}).waitFor();assert.equal(await page.getByLabel('筛选采集通道').inputValue(),channels[0].channelKey);
  await page.setViewportSize({width:390,height:844});await page.waitForTimeout(100);const mobile=await search.evaluate(input=>{const label=input.closest('label'),a=input.getBoundingClientRect(),b=label.querySelector('svg').getBoundingClientRect(),c=label.getBoundingClientRect();return {inside:a.top>=c.top&&a.bottom<=c.bottom&&b.top>=c.top&&b.bottom<=c.bottom,aligned:Math.abs((a.top+a.bottom-b.top-b.bottom)/2)<2,width:c.width};});assert.ok(mobile.inside&&mobile.aligned&&mobile.width>150,JSON.stringify(mobile));
  await viewport.evaluate(el=>{el.scrollTop=200;el.scrollLeft=200;});await page.waitForTimeout(100);const narrow=await viewport.evaluate(el=>({top:el.querySelector('th').getBoundingClientRect().top-el.getBoundingClientRect().top,left:el.scrollLeft,vertical:el.scrollTop}));assert.ok(narrow.vertical>0&&narrow.left>0&&narrow.top>=0&&narrow.top<3,JSON.stringify(narrow));
  assert.deepEqual(errors,[]);console.log('PASS central point pagination, overview, debounced search, layout and sticky table header');
 }finally{await browser?.close();if(server?.listening)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
