#!/usr/bin/env node
// Isolated interaction against the shared real ProjectSetup component.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),http=require('node:http'),os=require('node:os');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require(require.resolve('playwright',{paths:[__dirname]}));
const root=path.resolve(__dirname,'../..');
(async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'central-collection-'));let server,browser;
 try{
  fs.writeFileSync(path.join(dir,'entry.jsx'),`import React,{useState} from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import {ProjectSetup} from ${JSON.stringify(path.join(root,'web/workspaces/engineering/ProjectSetup.jsx'))};
function App(){const [pending,setPending]=useState(false);return <><output id="pending">{String(pending)}</output><ProjectSetup context={{business:'central',visible:true,project:{projectId:'fixture-project',name:'测试工程',status:'pending_activation',rowVersion:'1'},actorUserId:'fixture-user',epoch:1,csrfToken:'test',onPendingChange:setPending}}/></>};createRoot(document.getElementById('root')).render(<App/>);`);
  await build({entryPoints:[path.join(dir,'entry.jsx')],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},loader:{'.css':'empty','.svg':'text','.html':'text','.png':'dataurl'},logLevel:'silent'});
  server=http.createServer((req,res)=>{if(req.url==='/app.js'){res.setHeader('content-type','application/javascript');res.end(fs.readFileSync(path.join(dir,'app.js')));}else res.end('<div id="root"></div><script src="/app.js"></script>');});
  await new Promise((resolve,reject)=>server.once('error',reject).listen(0,'127.0.0.1',resolve));browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const page=await browser.newPage(),calls=[],errors=[];page.on('pageerror',error=>errors.push(error.message));
  await page.route('**/api/**',async route=>{calls.push(route.request().url());await route.fulfill({status:403,json:{message:'隔离夹具不允许持久化'}});});
  await page.goto(`http://127.0.0.1:${server.address().port}/`);
  await page.getByText('先添加一个采集通道').waitFor();assert.equal(await page.locator('.ps-source').count(),0);
  await page.locator('.ps-central-empty').getByRole('button',{name:'添加采集通道'}).click();assert.equal(await page.locator('.ps-source').count(),1);await page.getByLabel('装置 1 的点表').waitFor();
  await page.locator('.ps-source').first().getByLabel('采集通道装置 IP 地址').fill('192.0.2.10');
  assert.equal(await page.getByText('站点、设备与点表映射', {exact:false}).count(),0);await page.getByRole('button',{name:'重命名采集通道 1'}).click();await page.getByLabel('采集通道 1名称').fill('主变采集');await page.getByLabel('采集通道 1名称').press('Enter');assert.match(await page.locator('.ps-channel-summary').first().innerText(),/主变采集/);
  await page.getByRole('button',{name:'＋ 添加采集通道'}).click();assert.equal(await page.locator('.ps-source').count(),2);
  assert.equal(await page.locator('.ps-channel-table-heading').count(),1);assert.match(await page.locator('.ps-source').first().locator('.ps-channel-summary').innerText(),/192\.0\.2\.10/);
  await page.locator('.ps-source').last().getByRole('button',{name:/^移除/}).click();assert.equal(await page.locator('.ps-source').count(),1);
  await page.locator('.ps-channel-toggle').first().click();assert.equal(await page.locator('.ps-source').first().getByLabel('主变采集装置 IP 地址').inputValue(),'192.0.2.10');
  await page.getByRole('button',{name:'移除主变采集'}).click();await page.getByText('先添加一个采集通道').waitFor();assert.equal(await page.locator('.ps-source').count(),0);
  await page.locator('.ps-central-empty').getByRole('button',{name:'添加采集通道'}).click();assert.equal(await page.locator('.ps-source').count(),1);
  assert.equal(calls.length,0,'添加和移除是本地草稿操作');assert.deepEqual(errors,[]);console.log('PASS central collection empty state, first/add/remove/re-add using shared editor');
 }finally{await browser?.close();if(server?.listening)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
