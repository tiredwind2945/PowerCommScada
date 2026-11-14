#!/usr/bin/env node
// Isolated interaction against the shared real ProjectSetup component.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),http=require('node:http'),os=require('node:os');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require(require.resolve('playwright',{paths:[__dirname]}));
const root=path.resolve(__dirname,'../..');
(async()=>{
 const business=process.env.POWERCOMM_TEST_BUSINESS||'central';assert.ok(['forward','auxiliary','central'].includes(business));
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'central-collection-'));let server,browser;
 try{
  fs.writeFileSync(path.join(dir,'entry.jsx'),`import React,{useState} from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import ${JSON.stringify(path.join(root,'web/app/management-theme.css'))};
import ${JSON.stringify(path.join(root,'web/app/central-unified.css'))};
import ${JSON.stringify(path.join(root,'web/hosts/scada/scada.css'))};
import {ProjectSetup} from ${JSON.stringify(path.join(root,'web/workspaces/engineering/ProjectSetup.jsx'))};
function App(){const [pending,setPending]=useState(false);return <><output id="pending" hidden>{String(pending)}</output><ProjectSetup context={{business:'${business}',visible:true,project:{projectId:'fixture-project',name:'测试工程',status:'pending_activation',rowVersion:'1'},actorUserId:'fixture-user',epoch:1,csrfToken:'test',onPendingChange:setPending}}/></>};createRoot(document.getElementById('root')).render(<App/>);`);
  await build({entryPoints:[path.join(dir,'entry.jsx')],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},loader:{'.svg':'text','.html':'text','.png':'dataurl'},logLevel:'silent'});
  server=http.createServer((req,res)=>{if(req.url==='/app.js'){res.setHeader('content-type','application/javascript');res.end(fs.readFileSync(path.join(dir,'app.js')));}else if(req.url==='/app.css'){res.setHeader('content-type','text/css');res.end(fs.readFileSync(path.join(dir,'app.css')));}else{res.setHeader('content-type','text/html');res.end(`<meta name="viewport" content="width=device-width,initial-scale=1"><link rel="stylesheet" href="/app.css"><div class="pc-app-shell" data-business="${business}"><main class="pc-workspace-main"><div class="scada-workspace"><div id="root"></div></div></main></div><script src="/app.js"></script>`);}});
  await new Promise((resolve,reject)=>server.once('error',reject).listen(0,'127.0.0.1',resolve));browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const page=await browser.newPage(),calls=[],errors=[];page.on('pageerror',error=>errors.push(error.message));
  await page.route('**/api/**',async route=>{calls.push(route.request().url());await route.fulfill({status:403,json:{message:'隔离夹具不允许持久化'}});});
  await page.goto(`http://127.0.0.1:${server.address().port}/`);
  await page.getByText('先添加一个采集通道').waitFor();assert.equal(await page.locator('.ps-source').count(),0);
  if(business==='auxiliary'){await page.getByRole('button',{name:'辅控组态',exact:true}).click();await page.getByRole('heading',{name:'辅控工程快捷设置',exact:true}).waitFor();await page.getByRole('button',{name:'返回工程配置',exact:true}).click();assert.equal(await page.locator('.np-wizard:visible').count(),0);}
  await page.locator('.ps-central-empty').getByRole('button',{name:'添加采集通道'}).click();assert.equal(await page.locator('.ps-source').count(),1);await page.getByLabel('装置 1 的点表').waitFor();
  await page.locator('.ps-source').first().getByLabel('采集通道装置 IP 地址').fill('192.0.2.10');
  assert.equal(await page.getByText('站点、设备与点表映射', {exact:false}).count(),0);await page.getByRole('button',{name:'重命名采集通道 1'}).click();await page.getByLabel('采集通道 1名称').fill('主变采集');await page.getByLabel('采集通道 1名称').press('Enter');assert.match(await page.locator('.ps-channel-summary').first().innerText(),/主变采集/);
  await page.getByRole('button',{name:'＋ 添加采集通道'}).click();assert.equal(await page.locator('.ps-source').count(),2);
  assert.equal(await page.locator('.ps-channel-table-heading').count(),1);assert.match(await page.locator('.ps-source').first().locator('.ps-channel-summary').innerText(),/192\.0\.2\.10/);
  await page.locator('.ps-source').last().getByRole('button',{name:/^移除/}).click();assert.equal(await page.locator('.ps-source').count(),1);
  await page.locator('.ps-channel-toggle').first().click();assert.equal(await page.locator('.ps-source').first().getByLabel('主变采集装置 IP 地址').inputValue(),'192.0.2.10');
  await page.getByRole('button',{name:'移除主变采集'}).click();await page.getByText('先添加一个采集通道').waitFor();assert.equal(await page.locator('.ps-source').count(),0);
  await page.locator('.ps-central-empty').getByRole('button',{name:'添加采集通道'}).click();assert.equal(await page.locator('.ps-source').count(),1);
  const fieldHeights=await page.locator('.quick-acquisition-fields input,.quick-acquisition-fields select,.ps-central-file-prompt').evaluateAll(elements=>elements.map(element=>element.getBoundingClientRect().height));assert.ok(fieldHeights.every(height=>height===40),JSON.stringify(fieldHeights));
  for(const [width,height] of [[1920,1080],[1366,768],[390,844]]){
   await page.setViewportSize({width,height});assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),'shared acquisition fits '+width);
   if(process.env.SHARED_UI_CAPTURE_DIR){fs.mkdirSync(process.env.SHARED_UI_CAPTURE_DIR,{recursive:true});await page.screenshot({path:path.join(process.env.SHARED_UI_CAPTURE_DIR,`${business}-acquisition-${width}.png`),fullPage:true});}
  }
  await page.setViewportSize({width:1366,height:768});await page.evaluate(()=>{document.body.style.zoom='2';});assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),'shared acquisition fits 200% zoom');
  assert.equal(calls.length,0,'添加和移除是本地草稿操作');assert.deepEqual(errors,[]);console.log('PASS '+business+' collection empty state, first/add/remove/re-add using shared editor');
 }finally{await browser?.close();if(server?.listening)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
