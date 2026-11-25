#!/usr/bin/env node
// Shared production batch picker with real HTTP client validation and isolated responses.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require('playwright');
(async()=>{
 const root=path.resolve(__dirname,'../../web'),out=path.resolve(process.argv[2]||'/tmp/powercomm-shared-acquisition-reuse-browser');fs.mkdirSync(out,{recursive:true});
 await build({stdin:{resolveDir:root,loader:'jsx',contents:`import React from 'react';import {createRoot} from 'react-dom/client';import {Iec104ChannelSelection} from './features/forwarding/Iec104ChannelSelection.jsx';import {createForwardingClient} from './features/forwarding/client.mjs';import {planIec104ChannelBatch} from './features/forwarding/select-points.mjs';import './features/forwarding/forwarding.css';import './workspaces/engineering/engineering.css';
 const client=createForwardingClient({projectId:'project-1',revisionId:'draft-1',csrfToken:'fixture'});const selected={destinationId:'target-1',nodeId:'node-1',protocol:'iec104Server'};const mappings=[{destinationId:'target-1',sourcePointId:'old',expectedPointType:'single_point',iec104Address:{ioa:10}}];window.applied=null;
 createRoot(document.getElementById('root')).render(<Iec104ChannelSelection selected={selected} mappings={mappings} ranges={[]} channels={[{channelId:'ch-1',nodeId:'node-1',name:'装置一'}]} client={client} page={{revisionRowVersion:'4'}} editable busy={false} onApply={async options=>{window.applied=planIec104ChannelBatch({destination:selected,mappings,...options}).rows.map(row=>[row.point.id,row.outputIoa]);return '';}}/>);`},bundle:true,outfile:path.join(out,'fixture.js'),format:'esm',logLevel:'silent'});
 const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome',args:['--no-sandbox','--disable-dev-shm-usage']});
 try{
  for(const [business,width] of [['auxiliary',1366],['central',390]])for(const scenario of ['normal','missing','changed']){
   const page=await browser.newPage({viewport:{width,height:844}});const errors=[],calls=[];page.on('pageerror',e=>errors.push(e.message));
   const points=[['a','首点','single_point',90,1],['b','中间遥测','analog',2,13],['c','末点','single_point',1,1]].map(([pointId,name,type,ioa,typeId])=>({pointId,name,type,unit:'',sourceStatus:'active',sources:[{bindingId:'binding-'+pointId,channelId:'ch-1',nodeId:'node-1',enabled:true,ioa,typeId}]}));
   await page.route('**/*',async route=>{const url=new URL(route.request().url());if(url.pathname==='/')return route.fulfill({contentType:'text/html',body:'<html><meta name="viewport" content="width=device-width"><body style="margin:0"><link rel="stylesheet" href="/fixture.css"><main id="root"></main><script type="module" src="/fixture.js"></script></body></html>'});
    if(url.pathname==='/fixture.js'||url.pathname==='/fixture.css')return route.fulfill({path:path.join(out,url.pathname.slice(1))});
    if(url.pathname==='/api/v1/forwarding/sources/page'){
     const request=route.request().postDataJSON();calls.push(request);let body={schemaVersion:1,projectId:'project-1',revisionId:'draft-1',revisionRowVersion:scenario==='changed'?'5':'4',nodes:[{nodeId:'node-1'}],channels:[{channelId:'ch-1',nodeId:'node-1',name:'装置一'}],points,nextAfterPointId:'',totalCount:3,pageNumber:1,pageSize:100,totalPages:1};
     if(request.includeOriginalOrder)body.originalOrder=points.filter(p=>scenario!=='missing'||p.pointId!=='c').map((p,index)=>({pointId:p.pointId,fileId:'file-1',fileName:'原始点表.csv',sourceSheet:'',sourceSheetOrder:1,sourceOrder:index+1,sourceRow:index+2}));return route.fulfill({json:body});
    }return route.abort();
   });
   await page.goto('http://localhost/');await page.getByRole('checkbox',{name:'装置一',exact:true}).check();
   if(scenario==='changed'){await page.getByRole('alert').filter({hasText:'采集草稿已变化'}).waitFor();assert.equal(await page.evaluate(()=>window.applied),null);}
   else{
    await page.getByText('原始点表.csv',{exact:true}).first().waitFor();await page.getByLabel('结束点号',{exact:true}).fill('2');await page.getByRole('button',{name:'生成编号预览'}).click();
    if(scenario==='missing'){await page.getByRole('alert').filter({hasText:'点表原始顺序'}).waitFor();assert.equal(await page.evaluate(()=>window.applied),null);}
    else{await page.getByRole('button',{name:'应用到转发点表'}).click();await page.waitForFunction(()=>window.applied!==null);assert.deepEqual(await page.evaluate(()=>window.applied),[['a',11]]);}
   }
   assert.ok(calls.some(call=>call.includeOriginalOrder===true));assert.deepEqual(errors,[]);console.log(JSON.stringify({business,width,scenario,passed:true}));await page.close();
  }
 }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
