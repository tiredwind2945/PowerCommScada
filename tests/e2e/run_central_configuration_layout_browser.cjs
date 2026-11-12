#!/usr/bin/env node
// Layout regression against the real central collection/forwarding components and production CSS.
const assert = require('node:assert/strict');
const path = require('node:path');
const fs = require('node:fs');
const http = require('node:http');
const {build} = require(require.resolve('esbuild', {paths:[path.resolve(__dirname,'../../web')]}));
const {chromium} = require(require.resolve('playwright', {paths:[__dirname]}));
const web = path.resolve(__dirname, '../../web');
const source = `import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {ProjectSetup} from './workspaces/engineering/ProjectSetup.jsx';
import {SimpleForwarding} from './features/forwarding/SimpleForwarding.jsx';
import './workspaces/engineering/engineering.css';
import './app/central-theme.css';
function Fixture(){
 const [view,setView]=useState('collection');
 const [target,setTarget]=useState({destinationId:'target-1',name:'上送中心',protocol:'iec104Server',enabled:true,nodeId:'node-1',iec104Server:{listenAddress:'0.0.0.0',port:2404,commonAddress:1}});
 return <div className="pc-app-shell" data-business="central"><nav><button onClick={()=>setView('collection')}>采集测试</button><button onClick={()=>setView('forward')}>转发测试</button></nav><main id="engineering-main" style={{minWidth:0}}>
 {view==='collection'?<ProjectSetup context={{business:'central',visible:true,project:{projectId:'fixture-project',name:'测试工程',status:'pending_activation',rowVersion:'1'},actorUserId:'fixture-user',epoch:1,csrfToken:'test'}}/>:
 <SimpleForwarding context={{business:'central',revisionId:'r'}} page={{}} configuration={{destinations:[target],mappings:[{destinationId:'target-1',enabled:true}],iec104Ranges:[]}} selected={target} selectedId="target-1" mappings={[{enabled:true}]} nodes={['node-1']} sourceReady newProtocol="iec104Server" editable busy={false} conflict={false} unknown={null} rcdPending={false} accessBlocked={false} dirty={false} errors={[]} onProtocol={()=>{}} onAdd={()=>{}} onSelect={()=>{}} onPatch={v=>setTarget(t=>({...t,...v}))} onSettings={v=>setTarget(t=>({...t,iec104Server:{...t.iec104Server,...v}}))} onAll={()=>{}} onLoad={()=>{}} onSources={()=>{}} onSave={()=>{}} onPublish={()=>{}} onSelectPoints={()=>{}} onRemoveRange={()=>{}} onVerify={()=>{}} onCopy={()=>{}} onDiscardBlocked={()=>{}} onRemove={()=>{}}/>}</main></div>}
createRoot(document.getElementById('root')).render(<Fixture/>);`;
async function reachable(page,selector){const items=page.locator(selector);for(let i=0;i<await items.count();i++){const item=items.nth(i);await item.scrollIntoViewIfNeeded();const rect=await item.boundingBox();assert.ok(rect&&rect.x>=-1&&rect.x+rect.width<=page.viewportSize().width+1,`control ${i} cannot be reached inside viewport: ${JSON.stringify(rect)}`);}}
async function noHorizontalOverflow(page, selector){const dims=await page.locator(selector).evaluate(e=>({scroll:e.scrollWidth,client:e.clientWidth}));assert.ok(dims.scroll<=dims.client+1,`${selector} horizontal overflow: ${JSON.stringify(dims)}`);}
async function noOverlap(page, selector){const boxes=await page.locator(selector).evaluateAll(nodes=>nodes.map(n=>{const r=n.getBoundingClientRect();return {x:r.x,y:r.y,right:r.right,bottom:r.bottom,width:r.width,height:r.height,text:n.textContent.trim().slice(0,40)}}));
 for(let i=0;i<boxes.length;i++){assert.ok(boxes[i].width>=65,`field too narrow: ${JSON.stringify(boxes[i])}`);for(let j=i+1;j<boxes.length;j++){const a=boxes[i],b=boxes[j];assert.ok(a.right<=b.x+1||b.right<=a.x+1||a.bottom<=b.y+1||b.bottom<=a.y+1,`fields overlap: ${JSON.stringify({a,b})}`);}}return boxes;}
(async()=>{
 const result=await build({stdin:{contents:source,resolveDir:web,sourcefile:'central-layout-fixture.jsx',loader:'jsx'},bundle:true,platform:'browser',format:'iife',write:false,outdir:'out',logLevel:'silent',loader:{'.svg':'text','.html':'text','.png':'dataurl'},define:{'process.env.NODE_ENV':'"production"','import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'}});
 const js=result.outputFiles.find(f=>f.path.endsWith('.js')).contents,css=result.outputFiles.find(f=>f.path.endsWith('.css')).contents;
 const server=http.createServer((req,res)=>{if(req.url==='/app.js'){res.setHeader('content-type','text/javascript');res.end(js);}else if(req.url==='/app.css'){res.setHeader('content-type','text/css');res.end(css);}else {res.setHeader('content-type','text/html');res.end('<link rel="stylesheet" href="/app.css"><style>body{margin:0}.pc-app-shell>nav{position:absolute;z-index:99}.pc-app-shell>main{margin-left:260px;padding:54px 14px 14px;min-width:0}@media(max-width:600px){.pc-app-shell>main{margin-left:0;padding:54px 8px 8px}}</style><div id="root"></div><script src="/app.js"></script>');}});
 await new Promise((resolve,reject)=>server.once('error',reject).listen(0,'127.0.0.1',resolve));let browser;
 try {browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome',args:['--no-sandbox']});
 for(const width of [1200,390]){
  const page=await browser.newPage({viewport:{width,height:894}}),errors=[];page.on('pageerror',e=>errors.push(e.message));await page.route('**/api/**',route=>route.fulfill({status:403,json:{message:'隔离夹具不允许持久化'}}));
  await page.goto(`http://127.0.0.1:${server.address().port}/`);await page.locator('.ps-central-empty').getByRole('button',{name:'添加采集通道'}).click();
  await page.locator('.ps-channel-summary').waitFor();
  if(width===1200){const h=await page.locator('.ps-channel-table-heading > *').evaluateAll(ns=>ns.map(n=>n.getBoundingClientRect().x));const r=await page.locator('.ps-channel-summary > *').evaluateAll(ns=>ns.map(n=>n.getBoundingClientRect().x));assert.equal(h.length,r.length);for(let i=0;i<h.length;i++)assert.ok(Math.abs(h[i]-r[i])<=2,`header and cell ${i} misaligned: ${h[i]} != ${r[i]}`);}
  else {assert.equal(await page.locator('.ps-channel-table-heading').isVisible(),false);await noHorizontalOverflow(page,'html');await noHorizontalOverflow(page,'.quick-acquisition-region');await noHorizontalOverflow(page,'.ps-channel-summary');await reachable(page,'.ps-channel-summary > :is(button,strong,span)');}
  const inputs=await noOverlap(page,'.quick-forward--central .quick-acquisition-fields > label');assert.equal(inputs.length,2);assert.ok(inputs[1].width>=100,'IP address field too narrow');
  if(width===1200){assert.ok(inputs[1].y-inputs[0].y<2,`two connection fields should share a row: ${JSON.stringify(inputs)}`);}
  await reachable(page,'.quick-forward--central .quick-acquisition-fields > label :is(input,select)');
  assert.ok(await page.getByRole('button',{name:'编辑',exact:true}).isVisible());await page.getByRole('button',{name:'编辑',exact:true}).click();
  await page.getByLabel('采集通道装置 IP 地址').fill('192.0.2.10');assert.equal(await page.getByLabel('采集通道装置 IP 地址').inputValue(),'192.0.2.10');
  await page.screenshot({path:`/tmp/central-collection-layout-${width}.png`,fullPage:true});
  await page.getByLabel('装置 1 的点表').setInputFiles({name:'points.csv',mimeType:'text/csv',buffer:Buffer.from('名称,地址\n测试,1\n')});
  await page.getByLabel('替换 points.csv').waitFor();await page.getByRole('button',{name:'知道了'}).click();await page.getByLabel('替换 points.csv').setInputFiles({name:'replacement.csv',mimeType:'text/csv',buffer:Buffer.from('名称,地址\n测试二,2\n')});
  await page.getByLabel('替换 replacement.csv').waitFor();await page.getByRole('button',{name:'知道了'}).click();await noOverlap(page,'.quick-forward--central .quick-acquisition-fields > label');if(width===390){await noHorizontalOverflow(page,'html');await noHorizontalOverflow(page,'.quick-acquisition-region');await reachable(page,'.ps-channel-detail :is(input:not([type=file]),select,button)');}await page.screenshot({path:`/tmp/central-collection-replaced-${width}.png`,fullPage:true});
  await page.getByRole('button',{name:'转发测试'}).click();const forward=await noOverlap(page,'.sf-central-edit-grid > label');assert.equal(forward.length,5);
  if(width===1200)assert.ok(forward[4].y-forward[0].y<2,`forwarding fields should share a row: ${JSON.stringify(forward)}`);
  await reachable(page,'.sf-central-edit-grid > label input');
  await page.locator('.sf-target-table-wrap').evaluate(e=>e.scrollLeft=e.scrollWidth);await page.getByRole('button',{name:'编辑',exact:true}).click();await page.getByRole('button',{name:'选择点位'}).click();await page.getByLabel('目标名称').fill('调度中心');assert.equal(await page.getByLabel('目标名称').inputValue(),'调度中心');await page.screenshot({path:`/tmp/central-forward-layout-${width}.png`,fullPage:true});
  assert.deepEqual(errors,[]);await page.close();console.log(`PASS ${width}px collection (new/replaced) and forwarding layout, alignment and interactions`);
 }
 }finally{await browser?.close();await new Promise(resolve=>server.close(resolve));}
})().catch(e=>{console.error(e);process.exitCode=1});
