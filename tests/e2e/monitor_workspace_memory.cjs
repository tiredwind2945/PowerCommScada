'use strict';
// Fast regression for the unchanged-directory state-queue retention found by
// collector real-chain testing. All HTTP data is explicitly mocked here.
const assert=require('node:assert/strict');
const {chromium}=require('playwright');
(async()=>{
 const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_BIN||'/opt/google/chrome/chrome'});
 try{
  const {createDirectory,createStation,createEquipment}=await import('../../web/features/equipment/model.mjs');
  const directory=createDirectory('one'),station=createStation();directory.stations.push(station);
  for(let i=0;i<32;i++){const equipment=createEquipment(station.stationId);equipment.name=`D${i}`;for(let j=0;j<9;j++){equipment.slots.push({slotId:`s${j}`,name:`slot${j}`,allowedPointTypes:['single_point'],required:true,unit:''});equipment.pointBindings.push({bindingId:`b${j}`,slotId:`s${j}`,pointId:`p${i}-${j}`});}directory.equipment.push(equipment);}
  const page=await browser.newPage();let reads=0,denied=false;
  await page.addInitScript(()=>{const interval=window.setInterval;window.setInterval=(callback,ms,...args)=>interval(callback,ms===15000?50:ms,...args);});
  await page.route('**/api/**',async route=>{
   const url=new URL(route.request().url());let status=200,body;
   if(url.pathname.endsWith('/runtime/catalog/projects'))body={schemaVersion:1,purpose:'equipment',projects:[{projectId:'one',name:'one',status:'active',activeRevisionId:'r'}],nextAfterProjectId:null};
   else if(url.pathname.endsWith('/equipment/catalog')){reads++;status=denied?403:200;body=denied?{message:'revoked'}:{schemaVersion:2,projectId:'one',revisionId:'r',rowVersion:'1',scopeGraphVersion:'1',projectionOnly:true,projectScheme:'central',directory,items:directory.equipment,nextCursor:null};}
   else if(url.pathname.endsWith('/screens/published'))body={schemaVersion:1,projectId:'one',revisionId:'r',screens:[]};
   else {status=404;body={message:'not found'};}
   await route.fulfill({status,contentType:'application/json',body:JSON.stringify(body)});
  });
  await page.goto((process.env.TEST_ORIGIN||'http://127.0.0.1:5190')+'/tests/monitor-workspace.html?project=one');
  await page.getByRole('heading',{name:'尚无已发布画面'}).waitFor();
  const waitReads=async target=>{const until=Date.now()+60000;while(reads<target&&Date.now()<until)await page.waitForTimeout(100);assert.ok(reads>=target);};
  const cdp=await page.context().newCDPSession(page);
  const heap=async()=>{const samples=[];for(let i=0;i<3;i++){await cdp.send('HeapProfiler.collectGarbage');samples.push((await cdp.send('Runtime.getHeapUsage')).usedSize);}return Math.min(...samples);};
  await waitReads(10);const before=await heap();await waitReads(reads+300);const after=await heap();
  assert.ok(after-before<8*1024*1024,`unchanged directories retained ${(after-before)/1048576}MiB`);
  denied=true;await page.waitForFunction(()=>[...document.querySelectorAll('button')].find(button=>button.textContent==='设备业务页面')?.disabled);
  console.log(JSON.stringify({result:'PASS',reads,before,after,growthBytes:after-before,revocationCleared:true}));
 }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
