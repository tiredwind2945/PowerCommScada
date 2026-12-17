// Production report view with controlled API responses, for both equipment profiles.
const assert=require('node:assert/strict'), path=require('node:path'), http=require('node:http');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require('playwright');
(async()=>{
 const source=`import React from 'react';import {createRoot} from 'react-dom/client';
 import {Reports} from './features/reports/Reports.jsx';
 const business=new URLSearchParams(location.search).get('business');
 createRoot(document.getElementById('root')).render(<Reports context={{business,projectId:'p',actorUserId:'test',csrfToken:'test'}}/>);
 `;
 const built=await build({stdin:{contents:source,resolveDir:path.resolve(__dirname,'../../web'),loader:'jsx'},
  bundle:true,write:false,platform:'browser',format:'iife',loader:{'.css':'empty','.svg':'dataurl'},define:{'process.env.NODE_ENV':'"production"'}});
 const server=http.createServer((req,res)=>{
  if(req.url==='/app.js'){res.setHeader('Content-Type','text/javascript');res.end(built.outputFiles[0].text);}
  else{res.setHeader('Content-Type','text/html');res.end('<div id="root"></div><script src="/app.js"></script>');}
 });
 await new Promise(r=>server.listen(0,'127.0.0.1',r));
 const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
 try{
  for(const business of ['auxiliary','central']){
   const page=await browser.newPage();
   const errors=[];page.on('pageerror',error=>errors.push(error.message));
   await page.addInitScript(()=>{window.print=()=>{window.printInvoked=true;};});
   const task={schemaVersion:1,projectId:'p',operationId:'stats-test',kind:'statistics',fromDate:'2026-10-01',
    throughDate:'2026-10-01',pointIds:['p1'],toleranceMinutes:5,state:'completed',rowCount:2,algorithmVersion:'central-report-v3',
    generatedAt:'2026-10-02T00:00:00.000Z',frozen:{revisionId:'r'}};
   const rows=[
    {type:'statistics',pointId:'p1',name:'相电压', date:'2026-10-01',status:'retainedGap',validSlots:0,expectedSlots:8,retainedSlots:8,
     retainedFrom:'2026-10-01 08:00:00.250000000',evidence:{hours:[{status:'retainedGap'}]}},
    {type:'statistics',pointId:'p1',name:'相电压',date:'total',status:'partialRetainedGap',validSlots:0,expectedSlots:24,retainedSlots:8,
     retainedFrom:'2026-10-01 08:00:00.250000000',evidence:{}},
   ];
   await page.route('**/api/v1/reports**',async route=>{
    const url=new URL(route.request().url()),pathname=url.pathname;
    if(pathname.endsWith('/catalog'))return route.fulfill({json:{projectId:'p',points:[{pointId:'p1',name:'相电压',historySelected:true}],nextAfterPointId:null}});
    if(pathname.endsWith('/rows')||pathname.endsWith('/print'))return route.fulfill({json:{task,rows,offset:0}});
    if(pathname.endsWith('/reports'))return route.fulfill({json:{tasks:[task],nextAfter:null}});
    return route.fulfill({status:404,json:{message:'fixture'}});
   });
   await page.goto(`http://127.0.0.1:${server.address().port}/?business=${business}`);
   await page.getByRole('button',{name:'我的报表'}).click();
   await page.getByRole('button',{name:/区间统计.*已完成/}).click();
   const result=page.getByRole('region',{name:'报表结果，可横向滚动'});
   await result.getByText('历史已清理',{exact:true}).waitFor();
   await result.getByText('部分历史已清理',{exact:true}).waitFor();
   assert.equal(await result.getByText('清理影响 8 格',{exact:true}).count(),2);
   await result.getByText('详情',{exact:true}).first().click();
   await result.getByText('历史保留起点 2026-10-01 08:00:00.250000000').first().waitFor();
   await page.getByRole('button',{name:'打印',exact:true}).click();
   await page.waitForFunction(()=>window.printInvoked);
   const print=page.locator('.pc-report-print');
   assert.match(await print.textContent(),/部分历史已清理/);
   assert.equal(await print.getByText('清理影响 8 格',{exact:true}).count(),2);
   assert.deepEqual(errors,[]);
   await page.close();
  }
  console.log('PASS auxiliary and central shared report: retained gaps, totals and print');
 }finally{await browser.close();server.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
