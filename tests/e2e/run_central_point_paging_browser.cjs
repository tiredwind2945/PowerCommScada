#!/usr/bin/env node
// Isolated real DataBrowser: authorized source-order pagination and scoped overview.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),http=require('node:http'),os=require('node:os');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require(require.resolve('playwright',{paths:[__dirname]}));
const root=path.resolve(__dirname,'../..');
(async()=>{
 const business=process.env.POWERCOMM_TEST_BUSINESS||'central';assert.ok(['forward','auxiliary','central'].includes(business));
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'central-point-pages-'));let server,browser;
 try {
  fs.writeFileSync(path.join(dir,'entry.jsx'),`import React from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import {DataBrowser} from ${JSON.stringify(path.join(root,'web/features/data/DataBrowser.jsx'))};
import ${JSON.stringify(path.join(root,'web/app/central-theme.css'))};
createRoot(document.getElementById('root')).render(<DataBrowser context={{business:'${business}',mode:'realtime',visible:true,singleProject:true,actorUserId:'fixture',projectId:'p',projectName:'项目',onSessionExpired:()=>{}}}/>);`);
  await build({entryPoints:[path.join(dir,'entry.jsx')],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',loader:{'.svg':'text','.png':'dataurl','.html':'text'},define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},logLevel:'silent'});
  server=http.createServer((req,res)=>{if(req.url==='/host.css'){res.setHeader('content-type','text/css');res.end(fs.readFileSync(path.join(root,'web/hosts/scada/scada.css')));}else if(req.url==='/app.css'){res.setHeader('content-type','text/css');res.end(fs.readFileSync(path.join(dir,'app.css')));}else if(req.url==='/app.js'){res.setHeader('content-type','application/javascript');res.end(fs.readFileSync(path.join(dir,'app.js')));}else {res.setHeader('content-type','text/html');res.end(`<link rel="stylesheet" href="/app.css"><link rel="stylesheet" href="/host.css"><div class="pc-app-shell" data-business="${business}"><main class="pc-workspace-main"><div class="scada-workspace"><div id="ops-panel"><div id="root"></div></div></div></main></div><script src="/app.js"></script>`);}});
  await new Promise((resolve,reject)=>server.once('error',reject).listen(0,'127.0.0.1',resolve));browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const page=await browser.newPage(),requests=[],errors=[];let fingerprint='a'.repeat(64),indexFailure=false;page.on('pageerror',error=>errors.push(error.message));
  const key=(node,channel)=>Buffer.from(JSON.stringify([node,channel])).toString('base64url');
  const channels=[{channelKey:key('node','a'),nodeId:'node',channelId:'a',name:'通道 a',archived:false}];
  const points=Array.from({length:225},(_,i)=>({pointId:`p-${String(i).padStart(3,'0')}`,name:`点${i}`,unit:'',valueKind:'single_point',metadataRevisionId:'r',metadataUnavailable:false,sourceStatus:'active',sources:[{nodeId:'node',channelId:'a',bindingId:`b-${i}`,enabled:true}],canReadRealtime:i<100,canReadHistory:false,historySources:[],historyRecording:'unsupported'}));
  await page.addInitScript(()=>{window.testSockets=[];window.WebSocket=class {constructor(url){this.url=url;this.handlers={};window.testSockets.push(this);}addEventListener(name,fn){(this.handlers[name]||=[]).push(fn);}close(){this.closed=true;}emit(name,event){for(const fn of this.handlers[name]||[])fn(event);}};});
  await page.route('**/api/**',async route=>{
   const url=new URL(route.request().url()),fields=url.searchParams;requests.push(url.pathname+'?'+fields);
   if(url.pathname==='/api/v1/realtime/points/set'){
    const refs=JSON.parse(fields.get('points'));assert.ok(refs.length<=32);
    return route.fulfill({json:{schemaVersion:1,projectId:'p',points:refs.map(ref=>{const index=Number(ref.pointId.slice(2));return {...ref,availability:'current',state:{schemaVersion:1,projectId:'p',nodeId:'node',configRevision:'r',instanceId:'instance',streamId:'stream',sessionEpoch:'1',nextSequence:'1',availability:'current',point:{pointId:ref.pointId,bindingId:`b-${index}`,channelId:'a',sourceGeneration:'1',value:{kind:'singlePoint',value:false},quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:null},sourceTime:null,receivedTime:{seconds:String(2000-index),nanos:0}}}};})}});
   }
   if(url.pathname==='/api/v1/forwarding/runtime')return route.fulfill({json:{schemaVersion:1,projectId:'p',revisionId:'r',nodes:[]}});
   if(url.pathname==='/api/v1/forwarding/published')return route.fulfill({json:{schemaVersion:1,projectId:'p',revisionId:'r',revisionRowVersion:'1',configurationRowVersion:'0',contentSha256:'a'.repeat(64),configuration:{schemaVersion:2,projectId:'p',destinations:[],mappings:[],iec104Ranges:[]}}});
   if(url.pathname==='/api/v1/runtime/catalog/projects')return route.fulfill({json:{schemaVersion:1,purpose:'realtime',projects:[{projectId:'p',name:'项目',status:'active',activeRevisionId:'r'}],nextAfterProjectId:null}});
   if(url.pathname==='/api/v1/runtime/catalog/channels')return route.fulfill({json:{schemaVersion:1,purpose:'realtime',projectId:'p',activeRevisionId:'r',channels,nextAfterChannelKey:null}});
   if(url.pathname==='/api/v1/runtime/catalog/points'){
    if(indexFailure&&fields.get('indexOnly')==='1')return route.fulfill({status:503,json:{message:'模拟分页统计失败'}});
    if(fields.get('q')==='点1')await new Promise(resolve=>setTimeout(resolve,800));
    let selected=points.filter(point=>(!fields.get('q')||point.name.includes(fields.get('q')))&&(!fields.get('pointKind')||fields.get('pointKind')==='signal'));
    if(fields.get('afterPointId'))selected=selected.slice(selected.findIndex(p=>p.pointId===fields.get('afterPointId'))+1);
    const limit=Number(fields.get('limit')||100),rows=selected.slice(0,limit);return route.fulfill({json:{schemaVersion:1,purpose:'realtime',projectId:'p',activeRevisionId:'r',indexFingerprint:fingerprint,points:fields.get('indexOnly')==='1'?rows.map(({pointId})=>({pointId})):rows,nextAfterPointId:selected.length>limit?rows.at(-1).pointId:null}}).catch(()=>{});
   }
   return route.fulfill({status:404,json:{message:'not in fixture'}});
  });
  await page.goto(`http://127.0.0.1:${server.address().port}/`);
  await page.getByRole('navigation',{name:'点位列表分页'}).getByText('第 1 / 3 页',{exact:true}).waitFor();
  assert.equal(await page.getByRole('button',{name:'历史对比',exact:true}).count(),business==='forward'?0:1);

  const overview=page.getByRole('region',{name:'点位筛选与统计'}),statistics=overview.locator('#central-point-overview');
  assert.equal(await statistics.isVisible(),false,'statistics start collapsed to keep the table in view');
  const toolbar=overview.locator('.oc-list-head'),controls=toolbar.locator('.oc-search, select, .oc-button');
  const toolbarBoxes=await controls.evaluateAll(elements=>elements.map(element=>{const rect=element.getBoundingClientRect();return {top:rect.top,bottom:rect.bottom,height:rect.height};}));
  assert.ok(toolbarBoxes.every(box=>Math.abs(box.height-34)<1),JSON.stringify(toolbarBoxes));
  assert.ok(toolbarBoxes.every(box=>Math.abs(box.top-toolbarBoxes[0].top)<1&&Math.abs(box.bottom-toolbarBoxes[0].bottom)<1),JSON.stringify(toolbarBoxes));
  assert.equal(await page.locator('.pc-central-realtime h1, .pc-central-realtime h2').count(),0,'navigation already names the page');
  await page.setViewportSize({width:1920,height:1080});assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),'desktop layout has no page overflow');
  if(process.env.CENTRAL_SCREENSHOT_DIR){fs.mkdirSync(process.env.CENTRAL_SCREENSHOT_DIR,{recursive:true});await page.screenshot({path:path.join(process.env.CENTRAL_SCREENSHOT_DIR,'central-realtime-1920.png'),fullPage:true});}
  await page.setViewportSize({width:1366,height:768});assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),'medium layout has no page overflow');
  const pager=page.getByRole('navigation',{name:'点位列表分页'}),pagerBoxes=await pager.locator('.pc-table-page-controls button, .pc-table-page-jump input').evaluateAll(elements=>elements.map(element=>{const rect=element.getBoundingClientRect();return {top:rect.top,bottom:rect.bottom,height:rect.height};}));
  assert.equal(await pager.getByRole('button',{name:'上一页',exact:true}).count(),1);assert.equal(await pager.getByRole('button',{name:'下一页',exact:true}).count(),1);
  assert.ok(pagerBoxes.every(box=>Math.abs(box.height-34)<1&&Math.abs(box.top-pagerBoxes[0].top)<1&&Math.abs(box.bottom-pagerBoxes[0].bottom)<1),JSON.stringify(pagerBoxes));
  assert.equal(await pager.getByRole('button',{name:'首页'}).isDisabled(),true);assert.equal(await pager.getByRole('button',{name:'末页'}).isEnabled(),true);
  assert.equal(await page.locator('.pc-workspace-main').evaluate(element=>getComputedStyle(element).backgroundColor),'rgb(241, 245, 250)');
  assert.equal(await page.locator('.pc-central-point-table th').first().evaluate(element=>getComputedStyle(element).backgroundColor),'rgb(233, 240, 255)');
  if(process.env.CENTRAL_SCREENSHOT_DIR)await page.screenshot({path:path.join(process.env.CENTRAL_SCREENSHOT_DIR,'central-realtime-1366.png'),fullPage:true});
  await overview.getByRole('button',{name:'统计'}).click();assert.equal(await statistics.isVisible(),true);
  assert.match(await statistics.innerText(),/当前筛选点位\s*225/);assert.match(await statistics.innerText(),/当前页遥信\s*100/);
  const overviewItems=statistics.locator('> div');assert.equal(await overviewItems.count(),6);assert.equal(await overviewItems.locator('small').count(),0,'overview retains only the label and value rows');assert.doesNotMatch(await statistics.innerText(),/统计范围见各项说明|含预加载行，仅统计当前渲染范围/);
  await overview.getByRole('button',{name:'统计'}).click();assert.equal(await statistics.isVisible(),false);
  const viewport=page.locator('.pc-central-point-table');
  await page.waitForFunction(()=>window.testSockets.filter(s=>!s.closed).length===4);
  assert.equal(await viewport.locator('tbody tr[tabindex]').count(),100,'all page rows are rendered before scrolling');
  const beforeScroll=await page.evaluate(()=>window.testSockets.length);
  await viewport.evaluate(element=>{element.scrollTop=element.scrollHeight;});await page.waitForTimeout(100);
  assert.equal(await page.evaluate(()=>window.testSockets.length),beforeScroll,'scroll must not recreate subscriptions');
  await viewport.evaluate(element=>{element.scrollTop=0;});
  await page.evaluate(()=>{const socket=window.testSockets.find(s=>!s.closed&&JSON.parse(new URL(s.url).searchParams.get('points')).some(p=>p.pointId==='p-099'));const refs=JSON.parse(new URL(socket.url).searchParams.get('points'));socket.emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'PointStates',states:{schemaVersion:1,projectId:'p',points:refs.map(ref=>{const index=Number(ref.pointId.slice(2));return {...ref,availability:'current',state:{schemaVersion:1,projectId:'p',nodeId:'node',configRevision:'r',instanceId:'instance',streamId:'stream',sessionEpoch:'1',nextSequence:'2',availability:'current',point:{pointId:ref.pointId,bindingId:`b-${index}`,channelId:'a',sourceGeneration:'1',value:{kind:'singlePoint',value:ref.pointId==='p-099'},quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:null},sourceTime:null,receivedTime:{seconds:'2000',nanos:0}}}};})}})});});
  await page.waitForFunction(()=>document.querySelector('tr[aria-label^="点99，"]')?.getAttribute('aria-label')==='点99，当前有效');
  assert.equal(await page.evaluate(()=>window.testSockets.length),beforeScroll,'offscreen updates retain the same subscriptions');
  await pager.getByRole('button',{name:'末页'}).click();await page.getByRole('button',{name:'点200',exact:true}).waitFor();
  assert.equal((await page.getByRole('row',{name:/点200/}).locator('td').first().innerText()).trim(),'201');await page.getByRole('navigation',{name:'点位列表分页'}).getByText('第 3 / 3 页',{exact:true}).waitFor();
  await pager.getByRole('button',{name:'首页'}).click();await page.getByRole('button',{name:'点0',exact:true}).waitFor();await page.getByRole('button',{name:'接收时间排序'}).click();await page.waitForFunction(()=>document.querySelector('.pc-central-point-table tbody tr[tabindex] td:nth-child(2)')?.textContent.trim()==='点99');assert.equal(await page.getByRole('columnheader',{name:'接收时间排序'}).getAttribute('aria-sort'),'ascending');await page.getByRole('button',{name:'接收时间排序'}).click();await page.waitForFunction(()=>document.querySelector('.pc-central-point-table tbody tr[tabindex] td:nth-child(2)')?.textContent.trim()==='点0');assert.equal(await page.getByText('按读取时的本页接收时间排序；实时值仍会更新，再次点击可重新排序。').count(),0);assert.equal(await page.getByRole('button',{name:'重新统计页数'}).count(),0);
  const mark=requests.length;await page.getByRole('button',{name:'刷新'}).click();await page.getByRole('navigation',{name:'点位列表分页'}).getByText('第 1 / 3 页',{exact:true}).waitFor();assert.equal(requests.slice(mark).some(s=>s.includes('indexOnly=1')),false);
  fingerprint='b'.repeat(64);const changed=requests.length;await page.getByRole('button',{name:'刷新'}).click();await page.getByRole('navigation',{name:'点位列表分页'}).getByText('第 1 / 3 页',{exact:true}).waitFor();assert.ok(requests.slice(changed).some(s=>s.includes('indexOnly=1')));
  indexFailure=true;fingerprint='c'.repeat(64);await page.getByRole('button',{name:'刷新'}).click();await pager.getByText('页数统计失败').waitFor();assert.equal(await page.getByRole('button',{name:'重新统计页数'}).count(),0);indexFailure=false;await page.getByRole('button',{name:'刷新'}).click();await pager.getByText('第 1 / 3 页',{exact:true}).waitFor();
  const filters=page.locator('.pc-central-realtime .oc-filters'),search=page.getByLabel('搜索点名');
  assert.equal(await filters.getByRole('button',{name:'搜索',exact:true}).count(),0);assert.equal(await page.locator('.oc-list-head h2').count(),0);assert.equal(await page.getByRole('columnheader',{name:'单位',exact:true}).count(),0);
  const geometry=await search.evaluate(input=>{const label=input.closest('label'),icon=label.querySelector('svg'),a=input.getBoundingClientRect(),b=icon.getBoundingClientRect(),c=label.getBoundingClientRect();return {display:getComputedStyle(label).display,margin:getComputedStyle(label).margin,inside:a.top>=c.top&&a.bottom<=c.bottom&&b.top>=c.top&&b.bottom<=c.bottom,aligned:Math.abs((a.top+a.bottom-b.top-b.bottom)/2)<2};});assert.deepEqual(geometry,{display:'flex',margin:'0px',inside:true,aligned:true});
  await viewport.evaluate(el=>{el.scrollTop=el.scrollHeight/2;el.scrollLeft=60;});await page.waitForTimeout(100);const sticky=await viewport.evaluate(el=>{const header=el.querySelector('thead th'),box=el.getBoundingClientRect(),head=header.getBoundingClientRect();return {position:getComputedStyle(header).position,offset:head.top-box.top,expected:Math.max(0,document.querySelector('.oc-realtime-overview').getBoundingClientRect().bottom-box.top),scrolled:el.scrollTop,scrollLeft:el.scrollLeft};});assert.equal(sticky.position,'sticky');assert.ok(sticky.scrolled>0);assert.ok(Math.abs(sticky.offset-sticky.expected)<3,JSON.stringify(sticky));
  const firstSearch=page.waitForRequest(req=>new URL(req.url()).searchParams.get('q')==='点1');await search.fill('点1');await firstSearch;await search.fill('点20');await page.getByRole('navigation',{name:'点位列表分页'}).getByText('第 1 / 1 页',{exact:true}).waitFor();await page.waitForTimeout(900);assert.equal(await page.getByRole('button',{name:'点20',exact:true}).count(),1);assert.equal(await page.getByRole('button',{name:'点1',exact:true}).count(),0,'older delayed response must not replace latest search');
  await search.fill('');await page.getByRole('navigation',{name:'点位列表分页'}).getByText('第 1 / 3 页',{exact:true}).waitFor();
  await page.setViewportSize({width:390,height:844});await page.waitForTimeout(100);const mobile=await search.evaluate(input=>{const label=input.closest('label'),a=input.getBoundingClientRect(),b=label.querySelector('svg').getBoundingClientRect(),c=label.getBoundingClientRect();return {inside:a.top>=c.top&&a.bottom<=c.bottom&&b.top>=c.top&&b.bottom<=c.bottom,aligned:Math.abs((a.top+a.bottom-b.top-b.bottom)/2)<2,width:c.width};});assert.ok(mobile.inside&&mobile.aligned&&mobile.width>150,JSON.stringify(mobile));
  const mobileToolbarLeft=await page.locator('.oc-toolbar-actions').evaluate(element=>element.getBoundingClientRect().left),mobileSearchLeft=await page.locator('.oc-search').evaluate(element=>element.getBoundingClientRect().left);assert.ok(Math.abs(mobileToolbarLeft-mobileSearchLeft)<1,JSON.stringify({mobileToolbarLeft,mobileSearchLeft}));
  assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),'only the table may scroll horizontally');
  if(process.env.CENTRAL_SCREENSHOT_DIR){await search.evaluate(input=>input.blur());await page.screenshot({path:path.join(process.env.CENTRAL_SCREENSHOT_DIR,'central-realtime-390.png'),fullPage:true});}
  await viewport.evaluate(el=>{el.scrollTop=200;el.scrollLeft=200;});await page.waitForTimeout(100);const narrow=await viewport.evaluate(el=>({top:el.querySelector('th').getBoundingClientRect().top-el.getBoundingClientRect().top,expected:Math.max(0,document.querySelector('.oc-realtime-overview').getBoundingClientRect().bottom-el.getBoundingClientRect().top),left:el.scrollLeft,vertical:el.scrollTop}));assert.ok(narrow.vertical>0&&narrow.left>0&&Math.abs(narrow.top-narrow.expected)<3,JSON.stringify(narrow));
  await page.setViewportSize({width:1366,height:768});await page.evaluate(()=>{document.body.style.zoom='2';});
  assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),'200% zoom keeps horizontal scrolling within the table');
  assert.ok(await overview.getByRole('button',{name:'刷新'}).isVisible(),'toolbar actions remain available at 200% zoom');
  await page.evaluate(()=>{const table=document.querySelector('.pc-central-point-table').getBoundingClientRect(),bar=document.querySelector('.oc-realtime-overview').getBoundingClientRect();window.scrollBy(0,Math.max(0,table.top-bar.bottom+30));});
  await page.waitForTimeout(100);
  const zoomHeader=await page.evaluate(()=>{const bar=document.querySelector('.oc-realtime-overview').getBoundingClientRect(),head=document.querySelector('.pc-central-point-table thead th').getBoundingClientRect();return {barBottom:bar.bottom,headerTop:head.top};});
  assert.ok(zoomHeader.headerTop>=zoomHeader.barBottom-2,JSON.stringify(zoomHeader));
  assert.deepEqual(errors,[]);console.log('PASS '+business+' point pagination, overview, debounced search, layout and sticky table header');
 }finally{await browser?.close();if(server?.listening)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
