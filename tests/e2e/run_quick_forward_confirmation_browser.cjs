#!/usr/bin/env node
// Isolated React component browser fixture; no live services or devices.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const http=require('node:http');
const os=require('node:os');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require(require.resolve('playwright',{paths:[path.resolve(__dirname,'.')]}));
const root=path.resolve(__dirname,'../..');
(async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'quick-forward-browser-'));
 let server,browser;
 try{
  const simulation=process.env.QUICK_SIMULATION==='1';
  const entry=path.join(dir,'entry.jsx');
  fs.writeFileSync(entry,`import React,{useState} from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import {ProjectSetup} from ${JSON.stringify(path.join(root,'web/workspaces/engineering/ProjectSetup.jsx'))};
function App(){const [pending,setPending]=useState(false),[navigation,setNavigation]=useState(''),[revisionId,setRevisionId]=useState('');return <><output id="pending">{String(pending)}</output><output id="navigation">{navigation}</output><ProjectSetup context={{business:'forward',visible:true,project:{projectId:'fixture-project',name:'测试工程',status:'pending_activation',rowVersion:'1'},patrolUdpSimulation:${JSON.stringify(simulation?{projectId:'fixture-project',nodeId:'node1',remoteAddress:'127.0.0.1',remotePort:9300}:null)},revisionId,actorUserId:'fixture-user',epoch:1,csrfToken:'test',onPendingChange:setPending,onCommitted:info=>setRevisionId(info.revisionId),onAdvanced:setNavigation,onGenerateAndRun:()=>setNavigation('publish'),onStartEditing:()=>setNavigation('start-edit')}}/></>};createRoot(document.getElementById('root')).render(<App/>);`);
  await build({entryPoints:[entry],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},loader:{'.css':'empty','.svg':'text','.html':'text','.png':'dataurl'},logLevel:'silent'});
  server=http.createServer((req,res)=>{if(req.url==='/app.js'){res.setHeader('content-type','application/javascript');res.end(fs.readFileSync(path.join(dir,'app.js')));}else{res.setHeader('content-type','text/html');res.end('<div id="root"></div><script src="/app.js"></script>');}});
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const page=await browser.newPage(),calls=[],errors=[];
  let forwardConfig=null,sourceMismatch=false; let allowSave=false,allowPlan=false,issueBurst=false,readyPlan=false,missingResult=false,injectResolutions=false,resolutionIssue=false,allowGenerate=false,rejectGenerate=false,generated=false,savedSetup=null,lastRequestSetup=null,revisionId='',multiSheetExclusions=false;
  page.on('pageerror',error=>errors.push(error.message));
  await page.route('**/api/**',async route=>{
    const req=route.request(),url=new URL(req.url());calls.push({url:url.pathname,method:req.method()});
    if(!allowSave || (url.pathname==='/api/v1/engineering/plan' && !allowPlan))return route.fulfill({status:403,contentType:'application/json',body:JSON.stringify({message:'工程权限不足'})});
    const common={schemaVersion:'1',projectId:'fixture-project'};
    if(url.pathname==='/api/v1/engineering/initialize'){const request=req.postDataJSON();revisionId=request.revisionId;return route.fulfill({json:{...common,revisionId,operationId:request.operationId,action:'initialize',setupRowVersion:'1',revisionRowVersion:'1'}});}
    if(url.pathname==='/api/v1/engineering/setup' && req.method()==='POST'){const request=req.postDataJSON();lastRequestSetup=structuredClone(request.setup);savedSetup=request.setup;if(injectResolutions){savedSetup.resolutions={...savedSetup.resolutions,'ioa.old-a':'use_source','ioa.old-b':'keep_manual','channel.fixture':'keep_manual'};injectResolutions=false;}return route.fulfill({json:{...common,revisionId,operationId:request.operationId,action:'save',setupRowVersion:'2',revisionRowVersion:'2'}});}
    if(url.pathname==='/api/v1/engineering/setup' && req.method()==='GET')return route.fulfill({json:{...common,revisionId,projectName:'测试工程',projectRowVersion:'1',revisionRowVersion:savedSetup?'2':'1',setupRowVersion:savedSetup?'2':'1',nodeIds:[],setup:savedSetup,generationCurrent:generated}});
    if(url.pathname==='/api/v1/engineering/plan'){
      const source=savedSetup.sources[0],file=source.files[0];
      if(readyPlan){const files=savedSetup.sources.flatMap(source=>source.files.map(file=>({fileId:file.fileId,channelId:source.channelId,sheets:[],headers:[],sampleRows:[{row:2,cells:['样例'],plannedIoa:1,ioaSource:'sequence',...(!missingResult?{resultIoa:3}:{})}],excludedRows:2})));
        const reportedFiles=multiSheetExclusions?files.flatMap(file=>[{...file,sheetName:'遥信表',excludedRows:2},{...file,sheetName:'遥测表',excludedRows:3}]):files;
        return route.fulfill({json:{...common,revisionId,revisionRowVersion:'2',setupRowVersion:'2',ready:true,issueCount:0,issuesTruncated:false,issues:[],warnings:multiSheetExclusions?[{code:'CONTROL_SHEET_SKIPPED',message:'遥控表未自动生成控制点'}]:[],files:reportedFiles,candidates:[{pointId:'p1',name:'状态',type:'single_point',fileId:file.fileId,row:2},{pointId:'p2',name:'温度',type:'analog',fileId:file.fileId,row:3}],channels:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64)}});}
      if(resolutionIssue)return route.fulfill({json:{...common,revisionId,revisionRowVersion:'2',setupRowVersion:'2',ready:false,issueCount:1,issuesTruncated:false,issues:[{code:'IOA_SEQUENCE_CHANGED',message:'请确认地址变更',channelId:source.channelId,fileId:file.fileId,row:2,resolutionKey:'ioa.fixture'}],files:[{fileId:file.fileId,channelId:source.channelId,sheets:[],headers:[],sampleRows:[]}],candidates:[],channels:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64)}});
      const selected=!!file.sheetName;
      const issues=Array.from({length:issueBurst?10:1},(_,index)=>({code:selected?'IOA_INVALID':'SHEET_REQUIRED',message:selected?'须提供有效 IEC104 信息体地址':'请选择工作表',channelId:source.channelId,fileId:file.fileId,row:selected?3+index:0}));
      return route.fulfill({json:{...common,revisionId,revisionRowVersion:'2',setupRowVersion:'2',ready:false,issueCount:issueBurst?9470:issues.length,issuesTruncated:issueBurst,issues,files:[{fileId:file.fileId,channelId:source.channelId,sheets:[{name:'遥信'},{name:'遥测'}],headers:selected?(issueBurst?[{index:0,name:'装置点表'}]:[{index:0,name:'点名'},{index:1,name:'地址'}]):[],sampleRows:selected?[{row:3,cells:issueBurst?['点名','地址','类型']:['温度','100']}]:[]}],candidates:[],channels:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64)}});
    }
    if(url.pathname==='/api/v1/forwarding/draft' && req.method()==='GET')return route.fulfill({json:{schemaVersion:1,projectId:'fixture-project',revisionId,revisionRowVersion:'2',configurationRowVersion:'0',contentSha256:'a'.repeat(64),configuration:{schemaVersion:2,projectId:'fixture-project',destinations:[],mappings:[],iec104Ranges:[]}}});
    if(url.pathname==='/api/v1/forwarding/sources')return route.fulfill({json:{schemaVersion:1,projectId:'fixture-project',revisionId,revisionRowVersion:sourceMismatch?'2':forwardConfig?'3':'2',nodes:[{nodeId:'node1'}],points:[{pointId:'p1',name:'状态',type:'single_point',unit:'',sourceStatus:'active',sources:[{bindingId:'in1',channelId:'c1',nodeId:'node1',enabled:true,ioa:10,typeId:1}]},{pointId:'p2',name:'温度',type:'analog',unit:'',sourceStatus:'active',sources:[{bindingId:'in2',channelId:'c1',nodeId:'node1',enabled:true,ioa:20,typeId:13}]}],nextAfterPointId:''}});
    if(url.pathname==='/api/v1/forwarding/draft' && req.method()==='PUT'){const body=req.postDataJSON();assert.equal(body.expectedRevisionRowVersion,'2');assert.equal(body.expectedConfigurationRowVersion,'0');if(process.env.QUICK_SIMULATION_FAIL==='1')return route.fulfill({status:503,json:{message:'temporary unavailable'}});forwardConfig=body.configuration;return route.fulfill({json:{schemaVersion:1,projectId:'fixture-project',revisionId,operationId:body.operationId,configurationRowVersion:'1',revisionRowVersion:'3',contentSha256:'b'.repeat(64),replayed:false}});}
    if(url.pathname==='/api/v1/engineering/generate'){if(rejectGenerate)return route.fulfill({status:409,json:{message:'草稿已变化，请重新检查'}});if(!allowGenerate)return route.fulfill({status:403,contentType:'application/json',body:JSON.stringify({message:'工程权限不足'})});generated=true;const request=req.postDataJSON();return route.fulfill({json:{...common,revisionId,operationId:request.operationId,action:'generate',setupRowVersion:'2',revisionRowVersion:'2'}});}
    throw Error('unexpected request '+url.pathname);
  });
  const origin=`http://127.0.0.1:${server.address().port}/`;
  async function prepare(){
    savedSetup=null;forwardConfig=null;revisionId='';generated=false;calls.length=0;
    allowSave=true;allowPlan=true;readyPlan=true;allowGenerate=true;missingResult=false;rejectGenerate=false;
    await page.goto(origin);
    await page.getByLabel('采集通道装置 IP 地址').fill('127.0.0.1');
    await page.getByLabel('装置 1 的点表').setInputFiles({name:'points.csv',mimeType:'text/csv',buffer:Buffer.from('name,type,ioa,typeId\n状态,single_point,10,1\n')});
    await page.getByLabel('接收端 IP 地址').fill('127.0.0.1');
  }
  const generatedCalls=()=>calls.filter(call=>call.url==='/api/v1/engineering/generate').length;
  await prepare();
  assert.equal(await page.getByText('高级检查',{exact:true}).count(),0);
  missingResult=true;
  await page.getByRole('button',{name:'保存草稿',exact:true}).click();
  const saveConfirm=page.getByRole('button',{name:'确认地址并保存草稿'});
  await saveConfirm.waitFor();assert.equal(await saveConfirm.isDisabled(),true);
  assert.equal(generatedCalls(),0,'incomplete samples cannot generate');
  missingResult=false;
  await page.getByRole('button',{name:'重新检查',exact:true}).click();
  await saveConfirm.waitFor();assert.equal(await saveConfirm.isEnabled(),true);
  assert.equal(generatedCalls(),0,'review occurs before generation');
  await page.getByLabel('points装置 IP 地址').fill('127.0.0.3');
  await saveConfirm.waitFor({state:'detached'});
  assert.equal(generatedCalls(),0,'changing source invalidates confirmation');
  await page.getByRole('button',{name:'保存草稿',exact:true}).click();
  await saveConfirm.waitFor();
  await page.getByLabel('接收端 IP 地址').fill('127.0.0.2');
  await saveConfirm.waitFor({state:'detached'});
  assert.equal(generatedCalls(),0,'changing receiver invalidates confirmation');
  await page.getByRole('button',{name:'保存草稿',exact:true}).click();
  await saveConfirm.waitFor();await page.getByRole('button',{name:'取消',exact:true}).click();
  assert.equal(generatedCalls(),0,'cancelling does not generate');
  await page.getByRole('button',{name:'保存草稿',exact:true}).click();
  await saveConfirm.waitFor();await saveConfirm.click();
  await page.getByText(/已保存 2 个点位和转发映射到草稿/).waitFor();
  assert.equal(generatedCalls(),1);assert.equal(forwardConfig.destinations[0].udpSender.remoteAddress,'127.0.0.2');
  assert.equal(await page.locator('#navigation').textContent(),'','saving does not publish');
  await prepare();
  await page.getByRole('button',{name:'发布并运行',exact:true}).click();
  const publishConfirm=page.getByRole('button',{name:'确认地址并继续发布'});
  await publishConfirm.waitFor();assert.equal(generatedCalls(),0,'publish waits for review');
  await publishConfirm.click();
  await page.waitForFunction(()=>document.querySelector('#navigation').textContent==='publish');
  assert.equal(generatedCalls(),1);assert.ok(forwardConfig,'mapping is saved before requesting publication');
  await prepare();rejectGenerate=true;
  await page.getByRole('button',{name:'发布并运行',exact:true}).click();
  await publishConfirm.waitFor();await publishConfirm.click();
  await page.getByRole('alert').first().getByText('草稿已变化，请重新检查').waitFor();
  assert.equal(await page.locator('#navigation').textContent(),'','a stale draft cannot publish');
  assert.equal(forwardConfig,null,'a stale draft cannot save forwarding');
  await prepare();
  await page.getByLabel('转发协议').selectOption('iec104Server');
  await page.getByLabel('本机监听 IP').fill('127.0.0.1');
  await page.locator('.quick-setup-row').filter({has:page.getByLabel('转发协议')}).getByText('连接高级设置').click();
  await page.getByLabel('监听端口').fill('2405');
  await page.getByLabel('转发公共地址').fill('8');
  await page.getByRole('button',{name:'保存草稿',exact:true}).click();
  await saveConfirm.waitFor();await saveConfirm.click();
  await page.getByText(/已保存 2 个点位和转发映射到草稿/).waitFor();
  assert.equal(forwardConfig.destinations[0].protocol,'iec104Server');
  assert.equal(forwardConfig.destinations[0].iec104Server.port,2405);
  assert.equal(forwardConfig.destinations[0].iec104Server.commonAddress,8);
  assert.deepEqual(forwardConfig.mappings.map(m=>m.iec104Address),[{ioa:10,typeId:30},{ioa:20,typeId:36}]);
  assert.equal(await page.locator('#navigation').textContent(),'','IEC 104 draft save does not publish');
  assert.deepEqual(errors,[]);
  console.log('quick forwarding address review: incomplete evidence, invalidation, save and publish; IEC 104 draft and IOAs passed');
 }finally{await browser?.close();await new Promise(resolve=>server?.close(resolve)||resolve());fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
