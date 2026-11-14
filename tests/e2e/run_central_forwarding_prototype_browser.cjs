#!/usr/bin/env node
// Exercise the reviewed central target editor with shared mutation callbacks.
const assert=require('node:assert/strict'),path=require('node:path');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require('playwright');
(async()=>{
 const business=process.env.POWERCOMM_TEST_BUSINESS||'central';assert.ok(['forward','auxiliary','central'].includes(business));
 const root=path.resolve(__dirname,'../../web');
 const source=`import React,{useState} from 'react';import {createRoot} from 'react-dom/client';import {SimpleForwarding} from './features/forwarding/SimpleForwarding.jsx';
 function Fixture(){const [target,setTarget]=useState({destinationId:'target-1',name:'上送中心',protocol:'iec104Server',enabled:true,nodeId:'node-1',iec104Server:{listenAddress:'0.0.0.0',port:2404,commonAddress:1}}),[calls,setCalls]=useState([]),[readonly,setReadonly]=useState(false);const hit=x=>setCalls(v=>[...v,x]);return <><button onClick={()=>setReadonly(v=>!v)}>切换权限</button><output>{calls.join(',')}</output><SimpleForwarding context={{business:'${business}',revisionId:'r'}} page={{}} configuration={{destinations:target?[target]:[],mappings:target?[{destinationId:'target-1',enabled:true}]:[],iec104Ranges:[]}} selected={target} selectedId={target?'target-1':''} mappings={target?[{enabled:true}]:[]} nodes={['node-1']} sourceReady newProtocol="iec104Server" editable={!readonly} busy={false} conflict={false} unknown={null} rcdPending={false} accessBlocked={false} dirty={false} errors={[]} onProtocol={()=>{}} onAdd={()=>{}} onSelect={()=>{}} onPatch={v=>setTarget(t=>({...t,...v}))} onSettings={v=>setTarget(t=>({...t,iec104Server:{...t.iec104Server,...v}}))} onAll={()=>hit('all')} onLoad={()=>{}} onSources={()=>{}} onSave={()=>{}} onPublish={()=>{}} onSelectPoints={()=>hit('points')} onRemoveRange={()=>{}} onVerify={()=>{}} onCopy={()=>{}} onDiscardBlocked={()=>{}} onRemove={()=>{setTarget(null);hit('removed')}}/></>};createRoot(document.getElementById('root')).render(<Fixture/>);`;
 const bundle=await build({stdin:{contents:source,resolveDir:root,sourcefile:'central-forwarding-fixture.jsx',loader:'jsx'},bundle:true,platform:'browser',format:'iife',write:false,logLevel:'silent',loader:{'.css':'empty'},define:{'process.env.NODE_ENV':'"production"'}});
 const browser=await chromium.launch({headless:true,executablePath:'/usr/bin/google-chrome',args:['--no-sandbox']});
 try{const page=await browser.newPage(),errors=[];page.on('pageerror',e=>errors.push(e.message));await page.setContent('<div id="root"></div>');await page.addScriptTag({content:bundle.outputFiles[0].text});
  await page.getByLabel('目标名称').fill('调度中心');assert.equal(await page.getByLabel('目标名称').inputValue(),'调度中心');
  await page.getByLabel('监听端口').fill('2405');assert.equal(await page.getByLabel('监听端口').inputValue(),'2405');
  await page.getByRole('button',{name:'选择点位'}).click();assert.match(await page.locator('output').textContent(),/points/);
  await page.getByText('更多连接与点位设置').click();await page.getByRole('button',{name:'全选当前节点采集点'}).click();assert.match(await page.locator('output').textContent(),/all/);
  await page.getByRole('button',{name:'移除目标',exact:true}).click();await page.getByRole('button',{name:'取消',exact:true}).click();assert.equal(await page.getByText('调度中心').count(),1);
  await page.getByRole('button',{name:'切换权限'}).click();assert.equal(await page.getByLabel('目标名称').isDisabled(),true);assert.equal(await page.getByRole('button',{name:'移除目标',exact:true}).isDisabled(),true);
  await page.getByRole('button',{name:'切换权限'}).click();await page.getByRole('button',{name:'移除目标',exact:true}).click();await page.getByRole('button',{name:'确认移除草稿目标'}).click();assert.match(await page.locator('output').textContent(),/removed/);assert.deepEqual(errors,[]);console.log('PASS '+business+' forwarding prototype editor: edit, point selection, authorization and removal');
 }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
