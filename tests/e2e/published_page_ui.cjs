const assert=require('node:assert/strict');
const path=require('node:path');
const {chromium}=require('playwright');
(async()=>{
 const {createServer}=await import('../../web/node_modules/vite/dist/node/index.js');
 const {publishedFixture}=await import('../../web/tests/fixtures/published-configuration.mjs');
 const server=await createServer({configFile:path.resolve('web/vite.config.mjs'),server:{host:'127.0.0.1',port:0}});
 let browser;
 try{
  await server.listen();
  const base=publishedFixture(),deviceId=base.directory.equipment[0].equipmentId;
  base.directory.equipment[0].pointBindings[0].pointId='point-099999';
  const calls=[],errors=[];let status=200,lateResolve;
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_BIN||'/usr/bin/google-chrome',args:['--no-sandbox']});
  const page=await browser.newPage();page.on('pageerror',e=>errors.push(String(e)));
  await page.route('**/api/**',async route=>{
   const url=new URL(route.request().url());assert.equal(url.pathname,'/api/v1/engineering/published/page');
   const query=Object.fromEntries(url.searchParams);calls.push(query);
   if(status!==200)return route.fulfill({status,contentType:'application/json',body:JSON.stringify({message:'版本变化或权限失效'})});
   const {text='',channelId='',equipmentId='',afterPointId=''}=query;
   if(text==='slow')await new Promise(resolve=>{lateResolve=resolve;});
   const start=afterPointId?Number(afterPointId.slice(6))+1:0;
   const indexes=equipmentId||text==='last'?[99999]:Array.from({length:50},(_,i)=>start+i);
   const points=indexes.map(i=>({...base.points[0],pointId:`point-${String(i).padStart(6,'0')}`,name:`测点 ${i}`}));
   const body={...base,points,pointCount:100000,nextAfterPointId:equipmentId||text==='last'?null:points.at(-1).pointId,filter:{text,channelId,equipmentId}};
   await route.fulfill({contentType:'application/json',body:JSON.stringify(body)}).catch(()=>{});
  });
  const address=server.httpServer.address();await page.goto(`http://127.0.0.1:${address.port}/tests/published-page.html`);
  await page.getByText('工程共 100000 点',{exact:false}).waitFor();
  const pager=page.getByRole('navigation',{name:'已发布点表分页'});
  assert.equal(await page.locator('table[aria-label="已发布逻辑点与输入绑定"] tbody tr').count(),50);
  await pager.getByRole('button',{name:'下一页'}).click();await page.getByText('测点 50',{exact:true}).waitFor();
  assert.equal(calls.at(-1).afterPointId,'point-000049');assert.equal(calls.at(-1).expectedRevisionRowVersion,base.revisionRowVersion);
  await pager.getByRole('button',{name:'上一页'}).click();await page.getByText('测点 0',{exact:true}).waitFor();
  await page.getByLabel('查找已发布点位').fill('last');await page.getByText('测点 99999',{exact:true}).waitFor();
  assert.equal(await pager.getByRole('button',{name:'下一页'}).isDisabled(),true);
  await page.getByLabel('查找已发布点位').fill('slow');await page.waitForFunction(()=>document.querySelector('input[aria-label="查找已发布点位"]')?.value==='slow');
  for(let i=0;i<100&&!lateResolve;i++)await page.waitForTimeout(10);
  assert(lateResolve);await page.getByLabel('查找已发布点位').fill('last');await page.getByText('测点 99999',{exact:true}).waitFor();
  lateResolve();await page.waitForTimeout(100);assert.equal(await page.getByText('测点 0',{exact:true}).count(),0);
  await page.getByRole('button',{name:'设备测试入口'}).click();await page.getByRole('table',{name:'已发布设备点位绑定'}).getByRole('cell').filter({hasText:'测点 99999'}).waitFor();
  assert.equal(calls.at(-1).equipmentId,deviceId);
  status=403;await page.getByRole('button',{name:'刷新已发布配置'}).click();await page.getByText('版本变化或权限失效').waitFor();
  assert.equal(await page.getByRole('table',{name:'已发布设备点位绑定'}).count(),0);
  assert.deepEqual(errors,[]);console.log('PASS: 100k directory metadata, bounded rows, cursor/version, search, delayed response, device lookup and revoked output');
 }finally{if(browser)await browser.close();await server.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
