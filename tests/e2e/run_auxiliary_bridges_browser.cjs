// Real auxiliary runtime with simulated HTTP; no production service or database.
const {chromium}=require('playwright'),assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
(async()=>{
 const root=path.resolve(__dirname,'../..'),out=path.resolve(process.argv[2]||path.join(root,'runtime/auxiliary-bridges-browser'));fs.mkdirSync(out,{recursive:true});
 const {createServer}=await import(root+'/web/node_modules/vite/dist/node/index.js');
 const server=await createServer({root:root+'/web',configFile:root+'/web/vite.config.mjs',server:{host:'127.0.0.1',port:0}});
 const html=`<!doctype html><html><body style="margin:0"><div id="root"></div><script type="module">
 import React from 'react';import {createRoot} from 'react-dom/client';import {AuxiliaryRuntime} from '/features/auxiliary/AuxiliaryRuntime.jsx';
 const ids=Array.from({length:1100},(_,i)=>'p-'+String(i).padStart(4,'0'));
 const directory={projectId:'project',stations:[{stationId:'station',name:'测试站',code:'S'}],areas:[],equipment:ids.map((pointId,i)=>({equipmentId:'e-'+i,stationId:'station',areaId:'',category:'environment',name:'环境测点 '+i,code:'E'+i,configurationStatus:'ready',slots:[{slotId:'s-'+i,name:'温度',unit:'C',allowedPointTypes:['analog']}],pointBindings:[{slotId:'s-'+i,pointId}]}))};
 window.fixture={calls:[],invalid:0,denied:false,hidden:false};Object.defineProperty(document,'hidden',{get:()=>window.fixture.hidden,configurable:true});
 window.WebSocket=class {constructor(){window.fixture.ws=(window.fixture.ws||0)+1;throw Error('Large overview must not create point sockets');}};
 const original=window.fetch;window.fetch=async(url,options)=>{const u=new URL(url,location.href);if(!u.pathname.startsWith('/api/'))return original(url,options);window.fixture.calls.push(u.pathname);
 let body,status=200;if(u.pathname==='/api/v1/runtime/catalog/points') {const after=u.searchParams.get('afterPointId'),start=after?ids.indexOf(after)+1:0,selected=ids.slice(start,start+100);body={schemaVersion:1,projectId:'project',purpose:'realtime',activeRevisionId:'rev',points:selected.map(pointId=>({pointId,name:pointId,unit:'C',valueKind:'analog',metadataRevisionId:'rev',metadataUnavailable:false,sourceStatus:'active',sources:[{nodeId:'node',channelId:'channel',bindingId:'b-'+pointId,enabled:true}],canReadRealtime:true,canReadHistory:false,historySources:[]})),nextAfterPointId:start+100<ids.length?selected.at(-1):null};}
 else if(u.pathname==='/api/v1/realtime/points/summary'){const groups=JSON.parse(u.searchParams.get('groups'));window.fixture.batchMax=Math.max(window.fixture.batchMax||0,groups.reduce((n,g)=>n+g.points.length,0));window.fixture.summaryRequests=(window.fixture.summaryRequests||0)+1;if(window.fixture.denied){status=403;body={code:'POINT_ACCESS_DENIED',message:'授权已撤销'};}else body={schemaVersion:1,projectId:'project',configRevision:'rev',groups:groups.map(g=>({key:g.key,total:g.points.length,current:g.points.length,unknown:0}))};}
 else {status=403;body={code:'ACCESS_DENIED',message:'此隔离夹具不开放附加能力'};}
 return new Response(JSON.stringify(body),{status,headers:{'content-type':'application/json'}});};
 createRoot(document.getElementById('root')).render(React.createElement(AuxiliaryRuntime,{page:{projectId:'project',revisionId:'rev',rowVersion:'1',scopeGraphVersion:'1',directory},context:{visible:true,embeddedShell:true,onDirectoryInvalid:()=>window.fixture.invalid++},projectName:'辅控衔接验证'}));
 </script></body></html>`;
 server.middlewares.use(async(req,res,next)=>{if(req.url!='/__bridge.html')return next();res.setHeader('content-type','text/html');res.end(await server.transformIndexHtml('/__bridge.html',html));});
 server.middlewares.stack.unshift(server.middlewares.stack.pop());
 let browser;try{await server.listen();browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});const page=await browser.newPage({viewport:{width:1366,height:900}}),errors=[];page.on('pageerror',e=>errors.push(e.message));await page.goto('http://127.0.0.1:'+server.httpServer.address().port+'/__bridge.html');
 await page.getByText('当前范围使用数据可用性摘要；打开设备详情查看实时值和状态。',{exact:false}).waitFor({timeout:20000}).catch(async error=>{console.log(JSON.stringify({errors,fixture:await page.evaluate(()=>window.fixture),text:await page.locator('body').innerText()}));await page.screenshot({path:out+'/failure.png',fullPage:true});throw error;});
 let facts=await page.evaluate(()=>window.fixture);assert.ok(facts.summaryRequests>1);assert.ok(facts.batchMax<=128);assert.equal(facts.ws||0,0);assert.equal(facts.calls.filter(p=>p==='/api/v1/runtime/catalog/points').length,11);
 await page.screenshot({path:out+'/summary-1366.png',fullPage:true});
 await page.setViewportSize({width:390,height:844});await page.screenshot({path:out+'/summary-390.png',fullPage:true});
 await page.evaluate(()=>{window.fixture.hidden=true;document.dispatchEvent(new Event('visibilitychange'));});await page.waitForTimeout(300);const hiddenRequests=await page.evaluate(()=>window.fixture.summaryRequests);await page.waitForTimeout(1000);assert.equal(await page.evaluate(()=>window.fixture.summaryRequests),hiddenRequests);
 await page.evaluate(()=>{window.fixture.denied=true;window.fixture.hidden=false;document.dispatchEvent(new Event('visibilitychange'));});await page.waitForFunction(()=>window.fixture.invalid>0);await page.getByText('授权已撤销',{exact:false}).waitFor();assert.equal(await page.getByText('当前范围使用数据可用性摘要；打开设备详情查看实时值和状态。',{exact:false}).count(),0);
 assert.deepEqual(errors,[]);facts=await page.evaluate(()=>window.fixture);fs.writeFileSync(out+'/evidence.json',JSON.stringify({passed:true,scope:'mock HTTP / real AuxiliaryRuntime browser',facts},null,2));console.log(JSON.stringify({passed:true,summaryRequests:facts.summaryRequests,batchMax:facts.batchMax,catalogReads:facts.calls.filter(p=>p==='/api/v1/runtime/catalog/points').length}));
 }finally{if(browser)await browser.close();await server.close();}
})().catch(e=>{console.error(e);process.exitCode=1});
