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
   }else if(url.pathname==='/api/v1/screens/points')body={...common(),points:[],nextAfterPointId:null};
   else {status=404;body={message:'isolated fixture: unavailable'};}
   await route.fulfill({status,contentType:'application/json',body:JSON.stringify(body)});
  });
  await page.goto((process.env.TEST_ORIGIN||'http://127.0.0.1:5190')+'/tests/collector-editor.html');
  await page.getByRole('button',{name:'生成集电线路接线图',exact:true}).click();
  const dialog=page.getByRole('dialog',{name:'生成集电线路接线图'});
  await dialog.getByLabel('站名',{exact:true}).fill('隔离制图测试站');
  await dialog.getByLabel('新画面前缀',{exact:true}).fill('generated');
  await dialog.getByText('CSV设备清单与点位映射',{exact:true}).click();
  const csv=collectorCsvHeader+'\n'+Array.from({length:33},(_,i)=>`device-${i},D${String(i+1).padStart(2,'0')},同一长线路,F01,,dual,,,,,,`).join('\n');
  await dialog.getByLabel('设备与点位CSV').fill(csv);await dialog.getByRole('button',{name:'读取CSV预览'}).click();
  await dialog.getByRole('status').filter({hasText:'33台设备 · 2张画面'}).waitFor();
  assert.match(await dialog.getByRole('status').innerText(),/合并去重最多0\/288点/);
  await dialog.getByRole('button',{name:'保存整套草稿'}).click();await dialog.getByRole('alert').filter({hasText:'提交前引用检查拒绝'}).waitFor();assert.equal(scenes.size,0);
  await dialog.getByRole('button',{name:'保存整套草稿'}).click();await dialog.waitFor({state:'hidden'});
  assert.equal(batches,1);assert.equal(singleSaves,0);assert.equal(scenes.size,2);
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
