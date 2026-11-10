#!/usr/bin/env node
// Isolated component fixture: no live service or project changes.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),http=require('node:http'),os=require('node:os');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require(require.resolve('playwright',{paths:[__dirname]}));
const root=path.resolve(__dirname,'../..');
(async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'forward-channel-tree-'));let server,browser;
 try {
  fs.writeFileSync(path.join(dir,'entry.jsx'),`import React,{useState} from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import {ForwardChannelTree} from ${JSON.stringify(path.join(root,'web/features/data/ForwardChannelTree.jsx'))};
const channels=Array.from({length:80},(_,i)=>({channelKey:'key-'+i,nodeId:'node',channelId:'c-'+i,name:'采集 '+(i+1)}));
const configuration={destinations:[{destinationId:'out',nodeId:'node',name:'调度',enabled:true,protocol:'iec104Server',iec104Server:{listenAddress:'127.0.0.1',port:2404}}]};
const inputs={channels:[{id:'c-79',nodeId:'node',enabled:true,settings:{remoteAddress:'192.0.2.80',port:2404,commonAddress:1}}]};
const runtime={started:performance.now(),result:{nodes:[{nodeId:'node',outputs:[],observation:{status:'current',validForMillis:60000,runtimeStatistics:[{channelId:'c-79',state:'running',receivedPoints:'123',lastReceiveTime:'2026-11-10T10:00:00Z'}]}}]}};
function App(){const [selection,setSelection]=useState(null);return <><ForwardChannelTree channels={channels} configuration={configuration} inputs={inputs} runtime={runtime} selection={selection} onSelect={setSelection} onOverview={()=>setSelection(null)}/><output>{JSON.stringify(selection)}</output></>};createRoot(document.getElementById('root')).render(<App/>);`);
  await build({entryPoints:[path.join(dir,'entry.jsx')],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',logLevel:'silent'});
  server=http.createServer((req,res)=>{if(req.url==='/app.js'){res.setHeader('content-type','application/javascript');res.end(fs.readFileSync(path.join(dir,'app.js')));}else res.end('<div id="root"></div><script src="/app.js"></script>');});
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const page=await browser.newPage();await page.goto(`http://127.0.0.1:${server.address().port}/`);
  assert.equal(await page.locator('.pc-runtime-tree-item').count(),81);
  assert.equal(await page.getByText('查找通道').count(),0);assert.equal(await page.getByRole('button',{name:'运行总览'}).count(),0);
  const channel=page.getByRole('button',{name:'采集 80，运行中',exact:true});await channel.hover();assert.match(await page.getByRole('tooltip').innerText(),/192.0.2.80:2404/);assert.match(await page.getByRole('tooltip').innerText(),/累计接收 123 点值/);await channel.click();assert.match(await page.locator('output').innerText(),/"channelKey":"key-79"/);
  await page.getByRole('button',{name:'调度，待核验',exact:true}).click();assert.match(await page.locator('output').innerText(),/"destinationId":"out"/);
  await page.getByRole('button',{name:/采集通道/}).click();assert.equal(await page.getByRole('button',{name:'采集 80，运行中',exact:true}).count(),0);
  console.log('PASS: 80 channels, current status, hover details, selection and collapse');
 } finally {await browser?.close();if(server)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
