const {chromium}=require('playwright'),assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
(async()=>{
 const root=path.resolve(__dirname,'../..'),out=path.resolve(process.argv[2]||'/tmp/rule-capacity-browser');fs.mkdirSync(out,{recursive:true});
 const {createServer}=await import(root+'/web/node_modules/vite/dist/node/index.js');
 const server=await createServer({root:root+'/web',configFile:root+'/web/vite.config.mjs',server:{host:'127.0.0.1',port:0}});
 const html=`<!doctype html><html><body style="margin:0"><div id="root"></div><script type="module">
 import React from 'react';import {createRoot} from 'react-dom/client';
 import {AlarmEditor} from '/features/alarms/AlarmEditor.jsx';import {AlarmRuntime} from '/features/alarms/AlarmRuntime.jsx';import {CalculationEditor} from '/features/calculations/CalculationEditor.jsx';import {createRule} from '/features/alarms/model.mjs';
 import '/app/app-shell.css';
 const rules=Array.from({length:10000},(_,i)=>({rule:{...createRule('project','draft'),ruleId:'rule-'+String(i).padStart(5,'0'),nodeId:'node',pointId:'point',bindingId:'binding',channelId:'channel'},enabled:true,rowVersion:'1'}));
 const definitions=Array.from({length:4096},(_,i)=>({pointId:'output-'+String(i).padStart(4,'0'),valueType:'float64',unit:'V',maxSkewMillis:100,inputs:[{pointId:'input',nodeId:'node',valueType:'float64',unit:'V',maxAgeMillis:1000}],expression:{op:'ref',pointId:'input'}}));
 const context={visible:true,projectId:'project',revisionId:'draft',business:'central',editable:true,csrfToken:'test'};
 window.fixture={writes:0};const original=window.fetch;
 window.fetch=async(url,options={})=>{const u=new URL(url,location.href);if(!u.pathname.startsWith('/api/'))return original(url,options);if(options.method&&options.method!=='GET')window.fixture.writes++;
 let body;if(u.pathname==='/api/v1/alarms/draft')body={schemaVersion:1,projectId:'project',revisionId:'draft',revisionRowVersion:'1',rules};
 else if(u.pathname==='/api/v1/alarms/states')body={schemaVersion:1,projectId:'project',configRevision:'draft',states:rules.map(r=>({rule:r.rule,state:{rowVersion:'1',active:false,acknowledged:false,synchronized:false,indeterminate:true,occurrenceId:''}}))};
 else if(u.pathname==='/api/v1/calculations/draft')body={schemaVersion:1,projectId:'project',revisionId:'draft',revisionRowVersion:'1',configurationRowVersion:'1',contentSha256:'a'.repeat(64),configuration:{schemaVersion:1,projectId:'project',revisionId:'draft',definitions}};
 else body={message:'unused fixture endpoint'};
 return new Response(JSON.stringify(body),{status:body.message?403:200,headers:{'Content-Type':'application/json'}});};
 const root=createRoot(document.getElementById('root'));window.show=kind=>root.render(React.createElement(kind==='calc'?CalculationEditor:kind==='runtime'?AlarmRuntime:AlarmEditor,{key:kind,context}));window.show('editor');
 </script></body></html>`;
 server.middlewares.use(async(req,res,next)=>{if(req.url!='/__capacity.html')return next();res.setHeader('content-type','text/html');res.end(await server.transformIndexHtml('/__capacity.html',html));});server.middlewares.stack.unshift(server.middlewares.stack.pop());
 let browser;try{await server.listen();browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});const page=await browser.newPage({viewport:{width:1366,height:900}}),errors=[];page.on('pageerror',e=>errors.push(e.message));await page.goto('http://127.0.0.1:'+server.httpServer.address().port+'/__capacity.html');
 page.setDefaultTimeout(15000);const facts=[];
 for(const kind of ['editor','runtime','calc']){
  await page.evaluate(kind=>window.show(kind),kind);
  const pager=page.getByRole('navigation',{name:kind==='calc'?'计算定义分页':kind==='editor'?'告警规则分页':'当前告警分页'});await pager.waitFor({timeout:20000});
  const limit=kind==='calc'?41:100;
  if(kind==='calc')assert.equal(await page.getByRole('button',{name:/^output-/}).count(),100);else assert.equal(await page.locator('tbody tr').count(),100);
  await pager.getByRole('button',{name:'下一页'}).click();await pager.getByText('第 2 / '+limit+' 页',{exact:false}).waitFor();
  await pager.getByRole('button',{name:'上一页'}).click();
  if(kind==='editor')assert.equal(await page.getByRole('button',{name:'新建规则',exact:true}).isDisabled(),true);
  for(const width of [1366,390]){await page.setViewportSize({width,height:900});await pager.scrollIntoViewIfNeeded();await page.screenshot({path:out+'/'+kind+'-'+width+'.png'});const box=await pager.boundingBox();assert.ok(box.width<=width);}
  if(kind==='calc'){await page.getByRole('textbox',{name:'搜索计算定义'}).fill('output-4095');await page.getByRole('button',{name:'output-4095',exact:true}).click();await page.getByText('结果点 output-4095',{exact:true}).waitFor();assert.equal(await pager.count(),0);}
  facts.push({kind,total:kind==='calc'?4096:10000,pages:limit,viewports:[1366,390],paging:true});
 }
 assert.deepEqual(errors,[]);assert.equal(await page.evaluate(()=>window.fixture.writes),0);fs.writeFileSync(out+'/evidence.json',JSON.stringify({passed:true,scope:'real components / simulated HTTP',facts},null,2));console.log(JSON.stringify({passed:true,facts}));
 }finally{if(browser)await browser.close();await server.close();}
})().catch(e=>{console.error(e);process.exitCode=1});
