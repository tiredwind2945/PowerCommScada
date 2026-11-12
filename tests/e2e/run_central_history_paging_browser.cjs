// Isolated browser fixture: 60000 history directory entries, 100 per response.
const assert=require('node:assert/strict'),path=require('node:path');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require('playwright');
(async()=>{
 const root=path.resolve(__dirname,'../..');
 const source=`import React from 'react';import {createRoot} from 'react-dom/client';import {DataBrowser} from './features/data/DataBrowser.jsx';createRoot(document.getElementById('root')).render(<DataBrowser context={{business:'central',mode:'history',projectId:'p',projectName:'测试',visible:true,singleProject:true,actorUserId:'user',csrfToken:'csrf'}}/>);`;
 const bundle=await build({stdin:{contents:source,resolveDir:path.join(root,'web'),sourcefile:'history-fixture.jsx',loader:'jsx'},bundle:true,platform:'browser',format:'iife',write:false,logLevel:'silent',loader:{'.css':'empty','.svg':'dataurl','.png':'dataurl'},define:{'process.env.NODE_ENV':'"production"'}});
 const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome',args:['--no-sandbox']});
 try{const page=await browser.newPage(),errors=[],requests=[],historyRequests=[];page.on('pageerror',e=>errors.push(e.message));
 await page.route('http://localhost/**',async route=>{const url=new URL(route.request().url());
  if(url.pathname==='/')return route.fulfill({contentType:'text/html',body:'<div id="root"></div><script src="/app.js"></script>'});
  if(url.pathname==='/app.js')return route.fulfill({contentType:'text/javascript',body:bundle.outputFiles[0].text});
  const base={schemaVersion:1,purpose:'history',projectId:'p',activeRevisionId:'r'};
  if(url.pathname==='/api/v1/runtime/catalog/projects')return route.fulfill({json:{schemaVersion:1,purpose:'history',projects:[{projectId:'p',name:'测试',status:'active',activeRevisionId:'r'}],nextAfterProjectId:null}});
  if(url.pathname==='/api/v1/runtime/catalog/channels')return route.fulfill({json:{...base,channels:[],nextAfterChannelKey:null}});
  if(url.pathname==='/api/v1/history/points'){historyRequests.push(url.searchParams.get('pointId'));return route.fulfill({json:{schemaVersion:1,projectId:'p',pointId:url.searchParams.get('pointId'),from:{seconds:url.searchParams.get('fromSeconds'),nanos:Number(url.searchParams.get('fromNanos'))},through:{seconds:url.searchParams.get('throughSeconds'),nanos:Number(url.searchParams.get('throughNanos'))},samples:[],truncated:false,nextAfter:null}});}
  if(url.pathname==='/api/v1/runtime/catalog/points'){
   const after=url.searchParams.get('afterPointId');requests.push(after);const start=after?Number(after.slice(1))+1:0;
   const points=Array.from({length:100},(_,i)=>{const n=start+i;return {pointId:`p${String(n).padStart(5,'0')}`,name:`测点 ${n}`,unit:'',valueKind:'single_point',metadataRevisionId:'r',metadataUnavailable:false,sourceStatus:'active',sources:[],historyRecording:'realtime',historySources:['realtime'],canReadRealtime:false,canReadHistory:true};});
   return route.fulfill({json:{...base,points,nextAfterPointId:points.at(-1).pointId}});
  }
  return route.fulfill({status:404,json:{message:'unexpected fixture request'}});
 });
 await page.goto('http://localhost/');const picker=page.getByLabel('选择历史点位');await picker.locator('option[value="p00000"]').waitFor({state:'attached'});assert.equal(requests.length,1,'initial load must not fetch all 60000 points');
 await page.getByText('查找更多点位').click();await page.getByRole('button',{name:'下一页点位'}).click();await picker.locator('option[value="p00100"]').waitFor({state:'attached'});assert.equal(requests.at(-1),'p00099');
 await page.getByRole('button',{name:'上一页点位'}).click();await picker.locator('option[value="p00000"]').waitFor({state:'attached'});await picker.selectOption('p00000');const history=page.getByRole('region',{name:'测点 0历史'});await history.getByRole('button',{name:'查询历史'}).waitFor();assert.equal(historyRequests.length,0,'选择点位后等待手动查询');await history.getByRole('button',{name:'查询历史'}).click();await history.getByText('此时间范围暂无历史记录').waitFor();assert.deepEqual(historyRequests,['p00000']);await history.getByLabel('选择历史点位').selectOption('');await page.getByLabel('选择历史点位').locator('option[value="p00000"]').waitFor({state:'attached'});assert.deepEqual(errors,[]);
 console.log('PASS central history directory loads one page and preserves cursor navigation');
 }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
