'use strict';
// Browser integration of the real editor/generator. Persistence is explicitly
// mocked here; transaction and restart coverage belongs to the MySQL fixture.
const assert=require('node:assert/strict');
const {chromium}=require('playwright');
(async()=>{
 const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_BIN||'/opt/google/chrome/chrome'});
 try{
  const {collectorCsvHeader}=await import('../../web/features/screens/collector-generator.mjs');
  const page=await browser.newPage({viewport:{width:1920,height:1080}}),scenes=new Map();
  let revision=1,batches=0,singleSaves=0,rejectNext=true;
  await page.route('**/api/**',async route=>{
   const request=route.request(),url=new URL(request.url());let status=200,body;
   const common=()=>({schemaVersion:1,projectId:'collector-ui',revisionId:'draft',revisionRowVersion:String(revision)});
   if(url.pathname==='/api/v1/screens/batch'&&request.method()==='POST'){
    if(rejectNext){rejectNext=false;await route.fulfill({status:400,contentType:'application/json',body:JSON.stringify({message:'隔离测试：提交前引用检查拒绝'})});return;}
    const input=request.postDataJSON();assert.equal(input.expectedRevisionRowVersion,String(revision));assert.equal(input.screens.length,2);
    for(const entry of input.screens){assert.equal(entry.expectedScreenRowVersion,'0');assert.ok(!scenes.has(entry.scene.screenId));scenes.set(entry.scene.screenId,{scene:entry.scene,rowVersion:'1'});revision++;}
    batches++;body={...common(),operationId:input.operationId,screens:input.screens.map(entry=>({screenId:entry.scene.screenId,rowVersion:'1'}))};
   }else if(url.pathname==='/api/v1/screens/draft'){
    if(request.method()==='PUT'){
     const input=request.postDataJSON(),old=scenes.get(input.scene.screenId);assert.equal(input.expectedScreenRowVersion,old.rowVersion);assert.equal(input.expectedRevisionRowVersion,String(revision));
     const saved={scene:input.scene,rowVersion:String(Number(old.rowVersion)+1)};scenes.set(input.scene.screenId,saved);revision++;singleSaves++;body={...common(),...saved};
    }else if(url.searchParams.has('screenId'))body={...common(),...scenes.get(url.searchParams.get('screenId'))};
    else body={...common(),screens:[...scenes.values()].map(s=>({screenId:s.scene.screenId,name:s.scene.name,rowVersion:s.rowVersion}))};
   }else if(url.pathname==='/api/v1/screens/points')body={...common(),points:url.searchParams.get('search')==='A01'?[{pointId:'measure-1',name:'隔离制图测试站 A01 电压',unit:'kV',type:'analog',nodes:['node-1']}]:[],nextAfterPointId:null};
   else if(url.pathname==='/api/v1/draft-points/list')body={...common(),schemaVersion:'1',points:url.searchParams.get('text')==='A01'?[{pointId:'measure-1',name:'隔离制图测试站 A01 电压',type:'analog',unit:'kV',rowVersion:'1',iec104Inputs:[],historyPolicy:null}]:[],nextAfterPointId:null};
   else {status=404;body={message:'isolated fixture: unavailable'};}
   await route.fulfill({status,contentType:'application/json',body:JSON.stringify(body)});
  });
  const central=process.env.COLLECTOR_BUSINESS==='central';
  await page.goto((process.env.TEST_ORIGIN||'http://127.0.0.1:5190')+'/tests/collector-editor.html'+(central?'?business=central':''));
  await page.getByRole('button',{name:central?'从图片创建':'导入图片生成',exact:true}).click();
  const dialog=page.getByRole(central?'region':'dialog',{name:'从图片生成接线图'});
  if(central){assert.equal(await page.locator('.collector-inline').isVisible(),true);assert.equal(await page.locator('.sc-first-screen').isVisible(),false);}
  if(process.env.COLLECTOR_REVIEW_IMAGE){
   await dialog.getByLabel('选择图片').setInputFiles(process.env.COLLECTOR_REVIEW_IMAGE);
   await dialog.getByRole('status').filter({hasText:'疑似'}).waitFor();
   console.log('Review photo:',await dialog.getByRole('status').filter({hasText:'疑似'}).innerText());
   await dialog.getByRole('button',{name:'下一步：核对装置'}).click();
   assert.equal(await dialog.getByLabel('装置数量').inputValue(),'26');
   assert.equal(await dialog.locator('tbody tr').count(),26);
   await dialog.getByRole('button',{name:'上一步'}).click();
  }
  await dialog.getByLabel('选择图片').setInputFiles('docs/verification/evidence/collector-2026-11-03/sample-1920.png');
  await dialog.getByRole('status').filter({hasText:'识别到 32 个疑似变压器符号'}).waitFor();
  await dialog.getByRole('button',{name:'下一步：核对装置'}).click();
  assert.equal(await dialog.getByLabel('装置数量').inputValue(),'32');
  if(central){
   assert.deepEqual(await dialog.locator('thead th').allTextContents(),['编号','线路','出线支路','操作']);
   assert.equal(await dialog.getByLabel('device-1 branchBox').count(),0);
   assert.equal(await dialog.getByText('请填写编号',{exact:true}).count(),0);
   assert.equal(await dialog.getByLabel('device-1 code').inputValue(),'设备1');
   for(const width of [1920,1100,390]){
    await page.setViewportSize({width,height:900});
    const layout=await dialog.locator('.collector-device-table').evaluate(table=>{
     const cells=[...table.querySelectorAll('tbody tr:first-child td')];
     const controls=cells.map(cell=>cell.querySelector('input,select,button').getBoundingClientRect());
     return {tops:controls.map(rect=>rect.top),tableWidth:table.getBoundingClientRect().width,wrapperWidth:table.parentElement.clientWidth,scrollWidth:table.parentElement.scrollWidth};
    });
    assert.ok(Math.max(...layout.tops)-Math.min(...layout.tops)<2,`controls aligned at ${width}px: ${layout.tops}`);
    assert.ok(layout.scrollWidth>=layout.tableWidth-1);
    if(width===390)assert.ok(layout.scrollWidth>layout.wrapperWidth,'narrow table scrolls inside its container');
   }
   if(process.env.COLLECTOR_LAYOUT_SCREENSHOT)await page.screenshot({path:process.env.COLLECTOR_LAYOUT_SCREENSHOT,fullPage:true});
   await page.setViewportSize({width:1920,height:1080});
  }
  await dialog.getByLabel('装置数量').fill('3');
  assert.equal(await dialog.getByLabel('装置数量').inputValue(),'3');
  await dialog.getByRole('button',{name:'下一步：关联采集点'}).click();
  assert.equal(await dialog.getByRole('alert').filter({hasText:'请填写站名'}).count(),1);
  assert.equal(await dialog.getByLabel('站名',{exact:true}).getAttribute('aria-invalid'),'true');
  await page.waitForFunction(()=>document.activeElement?.getAttribute('aria-label')==='站名');
  await dialog.getByLabel('站名',{exact:true}).fill('隔离制图测试站');
  await dialog.getByRole('button',{name:'下一步：关联采集点'}).click();
  assert.equal(await dialog.getByRole('heading',{name:'关联采集点'}).isVisible(),true);
  await dialog.getByRole('button',{name:'上一步'}).click();
  await dialog.getByLabel('device-1 code').fill('设备4');
  await dialog.getByLabel('装置数量').fill('4');
  assert.equal(await dialog.locator('tbody tr').nth(3).locator('input').first().inputValue(),'设备1');
  await dialog.getByLabel('装置数量').fill('3');
  await dialog.getByLabel('device-1 code').fill('');
  await dialog.getByRole('button',{name:'4 预览与检查'}).click();
  assert.match(await dialog.getByRole('alert').filter({hasText:'装置的编号'}).innerText(),/第 1 台/);
  await dialog.getByLabel('device-1 code').fill('A01');
  await dialog.getByLabel('device-2 code').fill('A02');
  await dialog.getByLabel('device-3 code').fill('A03');
  await dialog.getByLabel('device-2 line').fill('');
  await dialog.getByRole('button',{name:'下一步：关联采集点'}).click();
  assert.match(await dialog.getByRole('alert').filter({hasText:'所属线路'}).innerText(),/第 2 台/);
  await dialog.getByLabel('device-2 line').fill('线路1');
  await dialog.getByRole('button',{name:'下一步：关联采集点'}).click();
  await dialog.getByRole('button',{name:'自动关联已采集测量点'}).click();
  await dialog.getByRole('status').filter({hasText:'自动关联 1 个测量点'}).waitFor();
  assert.match(await dialog.innerText(),/measure-1 · node-1/);
  await dialog.getByRole('button',{name:'上一步'}).click();
  await dialog.getByLabel('device-1 code').fill('A02');
  await dialog.getByText('画面选项',{exact:true}).click();
  await dialog.getByLabel('新画面前缀',{exact:true}).fill('generated');
  await dialog.getByText('CSV设备清单与点位映射',{exact:true}).click();
  const csv=collectorCsvHeader+'\n'+Array.from({length:33},(_,i)=>`device-${i},D${String(i+1).padStart(2,'0')},同一长线路,F01,,dual,,,,`).join('\n');
  await dialog.getByLabel('设备与点位CSV').fill(csv);await dialog.getByRole('button',{name:'读取CSV预览'}).click();
  await dialog.getByLabel('用途').selectOption('sample');
  await dialog.getByRole('button',{name:'下一步：关联采集点'}).click();
  assert.equal(await dialog.getByText('查看已关联点位').count(),0);
  await dialog.getByRole('button',{name:'下一步：预览与检查'}).click();
  await dialog.getByRole('status').filter({hasText:'33 台装置 · 2 张画面'}).waitFor();
  assert.match(await dialog.getByRole('status').filter({hasText:'33 台装置'}).innerText(),/未关联（可选）/);
  await dialog.getByRole('button',{name:'保存整套草稿'}).click();await dialog.getByRole('alert').filter({hasText:'提交前引用检查拒绝'}).waitFor();assert.equal(scenes.size,0);
  await dialog.getByRole('button',{name:'保存整套草稿'}).click();await dialog.waitFor({state:'hidden'});
  assert.equal(batches,1);assert.equal(singleSaves,0);assert.equal(scenes.size,2);
  assert.equal(scenes.get('generated-1').scene.collector.devices[0].branchBox,'F01');
  const anchor=scenes.get('generated-1').scene.collector.devices[0].anchorId;
  await page.locator(`[data-element-id="${anchor}"]`).click();await page.keyboard.press('ArrowRight');
  const save=page.getByRole('button',{name:'保存草稿',exact:true});await page.waitForFunction(()=>[...document.querySelectorAll('button')].some(b=>b.textContent==='保存草稿'&&!b.disabled));
  await page.getByRole('button',{name:'撤销',exact:true}).click();assert.equal(await save.isEnabled(),false);
  await page.getByRole('button',{name:'重做',exact:true}).click();await save.click();
  await page.waitForFunction(()=>[...document.querySelectorAll('button')].some(b=>b.textContent==='保存草稿'&&b.disabled));assert.equal(singleSaves,1);
  assert.equal(await page.evaluate(()=>Object.keys(localStorage).filter(k=>k.startsWith('powercomm.screenBatch.v1:')).length),0);
  console.log('PASS collector generator CSV → two-page atomic editor save → move/undo/redo → ordinary save; mocked persistence');
 }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
