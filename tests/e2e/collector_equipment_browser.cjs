'use strict';
const assert=require('node:assert/strict');
const {chromium}=require('playwright');

async function scenario(browser,loseResponse){
 const page=await browser.newPage({viewport:{width:1600,height:1000}});
 let revision=1,directoryVersion=0,putCount=0,batchCount=0,receipt;
 let directory={schemaVersion:1,projectId:'collector-ui',stations:[],areas:[],equipment:[]};
 const scenes=new Map();
 await page.route('**/api/**',async route=>{
  const req=route.request(),url=new URL(req.url()),common=()=>({schemaVersion:1,projectId:'collector-ui',revisionId:'draft',revisionRowVersion:String(revision)});
  let body;
  if(url.pathname==='/api/v1/screens/draft')body={...common(),screens:[...scenes.values()].map(s=>({screenId:s.screenId,name:s.name,rowVersion:'1'}))};
  else if(url.pathname==='/api/v1/equipment/draft'&&req.method()==='GET')body={...common(),rowVersion:String(directoryVersion),directory};
  else if(url.pathname==='/api/v1/equipment/draft'&&req.method()==='PUT'){
   const input=req.postDataJSON();assert.equal(input.expectedRevisionRowVersion,String(revision));assert.equal(input.expectedDirectoryRowVersion,String(directoryVersion));
   assert.equal(input.directory.stations[0].name,'测试站');assert.deepEqual(input.directory.equipment.map(e=>e.code),['B11','B16']);
   assert.equal(input.directory.equipment[0].pointBindings[0].pointId,'p-voltage');
   directory=input.directory;putCount++;directoryVersion++;revision++;
   receipt={...common(),operationId:input.operationId,directoryRowVersion:String(directoryVersion),contentSha256:'0'.repeat(64),replayed:false};
   if(loseResponse){loseResponse=false;await route.abort('failed');return;}
   body=receipt;
  }else if(url.pathname==='/api/v1/equipment/operations')body=receipt;
  else if(url.pathname==='/api/v1/screens/points')body={...common(),points:url.searchParams.get('search')==='B11'?[{pointId:'p-voltage',name:'测试站 B11 电压',unit:'kV',type:'analog',nodes:['node-1']}]:[],nextAfterPointId:null};
  else if(url.pathname==='/api/v1/draft-points/list')body={...common(),schemaVersion:'1',points:url.searchParams.get('text')==='B11'?[{pointId:'p-voltage',name:'测试站 B11 电压',type:'analog',unit:'kV',rowVersion:'1',iec104Inputs:[],historyPolicy:null}]:[],nextAfterPointId:null};
  else if(url.pathname==='/api/v1/screens/batch'&&req.method()==='POST'){
   const input=req.postDataJSON();assert.equal(input.expectedRevisionRowVersion,String(revision));assert.equal(input.screens.length,1);
  const scene=input.screens[0].scene;assert.equal(scene.collector.source,'configured');assert.equal(scene.collector.devices.length,2);
   assert.ok(scene.elements.some(e=>e.binding?.pointId==='p-voltage'));
   for(const [i,device] of scene.collector.devices.entries())assert.equal(scene.elements.find(e=>e.id===device.anchorId).equipmentId,directory.equipment[i].equipmentId);
   scenes.set(scene.screenId,scene);revision++;batchCount++;body={...common(),operationId:input.operationId,screens:[{screenId:scene.screenId,rowVersion:'1'}]};
  }else return route.fulfill({status:404,json:{message:'fixture unavailable'}});
  await route.fulfill({json:body});
 });
 await page.goto((process.env.TEST_ORIGIN||'http://127.0.0.1:5190')+'/tests/collector-editor.html');
 await page.getByRole('button',{name:'导入图片生成',exact:true}).click();
 const dialog=page.getByRole('dialog',{name:'从图片生成接线图'});
 async function fill(){
  await dialog.getByRole('button',{name:'下一步：核对装置'}).click();
  await dialog.getByLabel('站名',{exact:true}).fill('测试站');
  await dialog.getByLabel('装置数量').fill('2');
  await dialog.getByLabel('device-1 code').fill('B11');
  await dialog.locator('tbody tr').nth(1).locator('input').first().fill('B16');
  await dialog.getByRole('button',{name:'下一步：关联采集点'}).click();
  await dialog.getByRole('button',{name:'自动关联已采集测量点'}).click();
  await dialog.getByRole('status').filter({hasText:'自动关联 1 个'}).waitFor();
  await dialog.getByRole('button',{name:'下一步：预览与检查'}).click();
 }
 await fill();
 await dialog.getByRole('button',{name:'保存整套草稿'}).click();
 if(loseResponse){
  await dialog.getByRole('alert').filter({hasText:'设备保存结果待核验'}).first().waitFor();
  assert.equal(putCount,1);assert.equal(batchCount,0);
  await page.reload();
  await page.getByRole('button',{name:'核查原设备操作'}).click();
  await page.getByRole('button',{name:'核查原设备操作'}).waitFor({state:'hidden'});
  await page.getByRole('button',{name:'导入图片生成',exact:true}).click();
  await fill();
  await dialog.getByRole('button',{name:'保存整套草稿'}).click();
 }
 await dialog.waitFor({state:'hidden'});
 assert.equal(putCount,1);assert.equal(batchCount,1);assert.equal(directory.equipment.length,2);
 assert.equal(await page.evaluate(()=>Object.keys(sessionStorage).filter(k=>k.startsWith('powercomm.equipment.pending:')).length),0);
 await page.close();
}
(async()=>{const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_BIN||'/opt/google/chrome/chrome'});try{await scenario(browser,false);await scenario(browser,true);console.log('PASS create/reuse equipment, atomic screen save, lost-response reconciliation');}finally{await browser.close();}})().catch(error=>{console.error(error);process.exitCode=1;});
