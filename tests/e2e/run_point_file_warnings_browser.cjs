#!/usr/bin/env node
// File import checks use intercepted APIs; no live engineering data is saved.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require(require.resolve('playwright',{paths:[__dirname]}));
(async()=>{
 const business=process.env.POWERCOMM_TEST_ACQUISITION_BUSINESS||'forward';assert.ok(['forward','central','auxiliary'].includes(business));
 const root=path.resolve(__dirname,'../../web'),out=path.resolve(process.argv[2]||'/tmp/powercomm-point-file-import');fs.mkdirSync(out,{recursive:true});
 await build({stdin:{contents:`import React from 'react';import {createRoot} from 'react-dom/client';import './workspaces/engineering/engineering.css';import './app/management-theme.css';import './app/central-theme.css';import {ProjectSetup} from './workspaces/engineering/ProjectSetup.jsx';createRoot(document.getElementById('root')).render(<ProjectSetup context={{business:'${business}',visible:true,singlePage:true,project:{projectId:'project-1',name:'采集工程',status:'pending_activation',rowVersion:'1'},revisionId:'draft-1',actorUserId:'actor-1',epoch:1,csrfToken:'test',onPendingChange:value=>document.body.dataset.pending=String(value)}}/>);`,resolveDir:root,loader:'jsx'},bundle:true,outfile:path.join(out,'fixture.js'),format:'esm',define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},loader:{'.glb':'empty','.svg':'dataurl','.png':'dataurl','.html':'text'},logLevel:'silent'});
 let browser;try{
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const page=await browser.newPage({viewport:{width:1280,height:900}}),checks=[],writes=[],errors=[];let scenario='valid',allowPlan=false,planNeedsSheet=false,savedSetup=null;
  page.on('pageerror',e=>errors.push(e.message));
  await page.route('**/*',async route=>{
   const url=new URL(route.request().url());if(url.origin!=='http://localhost')return route.abort();
   if(url.pathname==='/')return route.fulfill({contentType:'text/html',body:'<!doctype html><meta name="viewport" content="width=device-width,initial-scale=1"><link rel="stylesheet" href="/fixture.css"><main class="pc-app-shell eg-app"><div id="root"></div></main><script type="module" src="/fixture.js"></script>'});
   if(['/fixture.js','/fixture.css'].includes(url.pathname))return route.fulfill({contentType:url.pathname.endsWith('.css')?'text/css':'text/javascript',body:fs.readFileSync(path.join(out,url.pathname))});
   if(url.pathname==='/api/v1/engineering/setup'&&route.request().method()==='GET')return route.fulfill({json:{schemaVersion:'1',projectId:'project-1',revisionId:'draft-1',projectName:'采集工程',projectRowVersion:'1',revisionRowVersion:savedSetup?'2':'1',setupRowVersion:savedSetup?'2':'1',pointCount:0,nodeIds:['node-1'],setup:savedSetup||{schemaVersion:1,projectId:'project-1',scheme:business,sources:[],drawings:[],resolutions:{}},generationCurrent:false,generationInputCurrent:false}});
   if(allowPlan&&url.pathname==='/api/v1/engineering/setup'&&route.request().method()==='POST'){
    const body=route.request().postDataJSON();savedSetup=body.setup;writes.push(url.pathname);return route.fulfill({json:{schemaVersion:'1',projectId:'project-1',revisionId:'draft-1',operationId:body.operationId,action:'save',setupRowVersion:'2',revisionRowVersion:'2'}});
   }
   if(allowPlan&&url.pathname==='/api/v1/engineering/plan'){
    const source=savedSetup.sources[0],file=source.files[0];writes.push(url.pathname);
    return route.fulfill({json:{schemaVersion:'1',projectId:'project-1',revisionId:'draft-1',revisionRowVersion:'2',setupRowVersion:'2',ready:false,issueCount:1,issues:[planNeedsSheet?{code:'SHEET_REQUIRED',message:'请选择工作表',channelId:source.channelId,fileId:file.fileId,row:0}:{code:'IOA_INVALID',message:'请核对起始地址',channelId:source.channelId,fileId:file.fileId,row:2}],files:[{fileId:file.fileId,channelId:source.channelId,sheets:[],headers:[],sampleRows:[]}],candidates:[],channels:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64)}});
   }
   if(url.pathname==='/api/v1/engineering/check-point-file'){
    const body=route.request().postDataJSON();checks.push(body);assert.equal(route.request().headers()['x-csrf-token'],'test');
    assert.equal(body.file.autoRecognize,true);assert.equal(body.file.ioaStart,1);assert.equal(body.operationId,undefined);
    if(scenario==='unavailable')return route.fulfill({status:503,json:{message:'点表检查暂时不可用，请重试。'}});
    if(body.preview){
      const {sheetName,offset,search}=body.preview;
      const names=Array.from({length:52},(_,i)=>'测点 '+(i+1)).filter(name=>name.includes(search));
      const rows=names.slice(offset,offset+50).map(name=>({row:Number(name.split(' ')[1])+1,cells:[name,'测试备注'],unreadable:false}));
      return route.fulfill({json:{schemaVersion:'1',projectId:'project-1',fileId:body.file.fileId,channelId:body.channelId,sha256:body.file.sha256,
        sheets:['遥信','遥调（备）'],sheetName:sheetName||'遥信',headerRow:1,headers:['名称','备注'],total:52,matched:names.length,offset,
        nextOffset:offset+rows.length<names.length?offset+rows.length:null,rows}});
    }
    if(scenario==='warnings')return route.fulfill({json:{schemaVersion:'1',projectId:'project-1',channelId:body.channelId,fileId:body.file.fileId,sha256:body.file.sha256,valid:true,generationEligible:false,issueCount:0,issues:[],warnings:[{code:'DEVICE_CHANNEL_NOTES_SKIPPED',message:'遥信 的表头外说明列未生成点位，请核对点名及现场地址。'},{code:'DEVICE_CHANNEL_NOTES_SKIPPED',message:'遥测 的表头外说明列未生成点位，请核对点名及现场地址。'},{code:'CONTROL_SHEET_SKIPPED',message:'遥控 未自动生成控制点；控制配置需另行核对。'},{code:'CONTROL_SHEET_SKIPPED',message:'遥调 未自动生成控制点；控制配置需另行核对。'},{code:'SHEET_SKIPPED',message:'其他工作表未处理'}],
      files:[{channelId:body.channelId,fileId:body.file.fileId,sheetName:'遥信',headers:[{index:0,name:'序号'},{index:1,name:'名称'}],
        sampleRows:[{row:2,cells:['1','开关状态'],plannedIoa:1}],review:{ruleVersion:require('../../contracts/point-recognition/v1/rules.json').ruleVersion,rowCount:52,units:[]}}]}});
    if(scenario==='recognized'){
     const sheets=[{name:'遥信'},{name:'遥测'}];return route.fulfill({json:{schemaVersion:'1',projectId:'project-1',channelId:body.channelId,fileId:body.file.fileId,sha256:body.file.sha256,valid:true,generationEligible:false,issueCount:0,issues:[],files:sheets.map(sheet=>({fileId:body.file.fileId,channelId:body.channelId,sheetName:sheet.name,sheets,headers:[],sampleRows:[]}))}});
    }
    if(scenario==='sheets'){
     const selected=body.file.sheetName;const issues=!selected?[{code:'SHEET_REQUIRED',message:'请选择工作表',row:0,channelId:body.channelId,fileId:body.file.fileId}]:selected==='工作表 A'?[{code:'IOA_INVALID',message:'信息体地址无效',row:2,channelId:body.channelId,fileId:body.file.fileId}]:[];
     return route.fulfill({json:{schemaVersion:'1',projectId:'project-1',channelId:body.channelId,fileId:body.file.fileId,sha256:body.file.sha256,valid:issues.length===0,generationEligible:false,issueCount:issues.length,issues,files:[{fileId:body.file.fileId,channelId:body.channelId,sheets:[{name:'工作表 A'},{name:'工作表 B'}],headers:[],sampleRows:[]}]}});
    }
    const invalid=scenario==='invalid';const issues=invalid?[{code:'TYPE_ID_REQUIRED',message:'缺少类型标识',row:32,channelId:body.channelId,fileId:body.file.fileId}]:[];
    return route.fulfill({json:{schemaVersion:'1',projectId:'project-1',channelId:body.channelId,fileId:body.file.fileId,sha256:body.file.sha256,valid:!invalid,generationEligible:false,issueCount:invalid?25:0,issues,warnings:[],files:[]}});
   }
   if(url.pathname.startsWith('/api/')){writes.push(url.pathname);return route.fulfill({status:500,json:{message:'Unexpected write'}});}
   return route.abort();
  });
  await page.goto('http://localhost/');
  await page.getByRole('button',{name:'添加采集通道'}).click();
  scenario='warnings';
  await page.getByLabel('装置 1 的点表',{exact:true}).setInputFiles({name:'warning.xlsx',mimeType:'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet',buffer:Buffer.from('warning-fixture')});
  const editor=page.getByRole('dialog',{name:'添加采集通道'});
  const warning=editor.locator('.pf-warning');
  await warning.waitFor();
  const ip=editor.getByLabel(/装置 IP 地址$/);
  await ip.fill('192.0.2.10');
  await warning.click();
  const viewer=page.getByRole('dialog',{name:/查看点表/});
  await viewer.getByText('遥信、遥测的表头外说明列未生成点位，请核对点名及现场地址。').waitFor();
  await viewer.getByText('遥控、遥调未自动生成控制点；控制配置需另行核对。').waitFor();
  await viewer.getByText('其他工作表未处理').waitFor();
  await page.keyboard.press('Escape');await viewer.waitFor({state:'hidden'});
  const view=editor.getByRole('button',{name:'查看',exact:true});
  await page.waitForFunction(()=>document.activeElement?.classList.contains('pf-view'));
  await view.click();
  await viewer.getByText('测点 50',{exact:true}).waitFor();
  await viewer.getByRole('button',{name:'下一页'}).click();
  await viewer.getByText('测点 52',{exact:true}).waitFor();
  await viewer.getByLabel('工作表',{exact:true}).selectOption('遥调（备）');
  await viewer.getByText('测点 1',{exact:true}).waitFor();
  await viewer.getByLabel('搜索当前工作表').fill('测点 51');
  await viewer.getByText('测点 51',{exact:true}).waitFor();
  assert.equal(await viewer.locator('.pf-grid tbody tr').count(),1);
  assert.equal(checks.at(-1).preview.sheetName,'遥调（备）');
  await viewer.getByRole('tab',{name:'单位与地址'}).click();
  await viewer.getByLabel('遥信 地址来源').selectOption('sequence');
  await viewer.getByLabel('遥信 起始地址').fill('300');
  await viewer.getByRole('tab',{name:'点表预览'}).click();
  await viewer.getByText('测点 51',{exact:true}).waitFor();
  await page.keyboard.press('Escape');
  await page.getByRole('button',{name:'继续核对'}).click();
  await viewer.getByRole('tab',{name:'单位与地址'}).click();
  assert.equal(await viewer.getByLabel('遥信 起始地址').inputValue(),'300');
  await viewer.getByRole('button',{name:'应用并重新检查'}).click();
  await viewer.getByText('已应用设置并完成检查。').waitFor();
  assert.equal(checks.filter(q=>!q.preview).at(-1).file.sheetReviews[0].address.start,300);
  await viewer.getByRole('button',{name:'返回'}).click();
  assert.equal(await ip.inputValue(),'192.0.2.10');
  await editor.getByRole('button',{name:'添加',exact:true}).click();
  const tableWarning=page.locator('.ps-channel-table .pf-warning');await tableWarning.waitFor();
  await tableWarning.click();await viewer.getByText('其他工作表未处理').waitFor();
  await viewer.getByRole('button',{name:'关闭'}).click();
  await page.getByRole('button',{name:'编辑warning'}).click();
  const edit=page.getByRole('dialog',{name:'编辑采集通道'});
  scenario='valid';await edit.getByLabel('替换 warning.xlsx',{exact:true}).setInputFiles({name:'valid.csv',mimeType:'text/csv',buffer:Buffer.from('name,type\n状态,single_point\n')});
  await edit.getByLabel('替换 valid.csv',{exact:true}).waitFor();await page.waitForFunction(()=>!document.querySelector('.ps-point-file-progress'));
  assert.equal(await edit.locator('.pf-warning').count(),0,'replacement removes old warnings');
  await edit.getByRole('button',{name:'取消'}).click();await page.locator('.ps-channel-table .pf-warning').waitFor();
  await page.getByRole('button',{name:'编辑warning'}).click();scenario='invalid';
  await page.getByLabel('替换 warning.xlsx',{exact:true}).setInputFiles({name:'invalid.csv',mimeType:'text/csv',buffer:Buffer.from('invalid')});
  const error=page.getByRole('dialog',{name:'点表检查未通过'});await error.getByText(/第 32 行/).waitFor();await error.getByRole('button',{name:'知道了'}).click();
  assert.deepEqual(writes,[]);assert.deepEqual(errors,[]);
  console.log(`PASS ${business}: grouped warnings, preview, search, rule application, focus and IP retention, table, replace, cancel and blocking errors`);
 }finally{await browser?.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
