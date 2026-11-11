#!/usr/bin/env node
// Isolated React component browser fixture for acquisition-first setup.
// No live services, devices or database.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const http=require('node:http');
const os=require('node:os');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require(require.resolve('playwright',{paths:[path.resolve(__dirname,'.')]}));
const root=path.resolve(__dirname,'../..');
(async()=>{
 const business=process.env.POWERCOMM_TEST_ACQUISITION_BUSINESS||'forward';assert.ok(['forward','central'].includes(business));const rowLimit=business==='central'?100000:40000;
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'quick-forward-cards-'));
 let server,browser;
 try{
  const entry=path.join(dir,'entry.jsx');
  fs.writeFileSync(entry,`import React,{useState} from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import {ProjectSetup} from ${JSON.stringify(path.join(root,'web/workspaces/engineering/ProjectSetup.jsx'))};
function App(){const [pending,setPending]=useState(false),[committed,setCommitted]=useState(''),[published,setPublished]=useState('');return <><output id="pending">{String(pending)}</output><output id="committed">{committed}</output><output id="publish-intent">{published}</output><ProjectSetup context={{business:'${business}',visible:true,project:{projectId:'fixture-project',name:'测试工程',status:'pending_activation',rowVersion:'1'},revisionId:'draft-1',actorUserId:'fixture-user',epoch:1,csrfToken:'test',onPendingChange:setPending,onCommitted:info=>setCommitted(info.revisionId),onAdvanced:()=>{},onGenerateAndRun:setPublished}}/></>};createRoot(document.getElementById('root')).render(<App/>);`);
  await build({entryPoints:[entry],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},loader:{'.css':'empty','.svg':'text','.html':'text','.png':'dataurl'},logLevel:'silent'});
  server=http.createServer((req,res)=>{if(req.url==='/app.js'){res.setHeader('content-type','application/javascript');res.end(fs.readFileSync(path.join(dir,'app.js')));}else{res.setHeader('content-type','text/html');res.end('<div id="root"></div><script src="/app.js"></script>');}});
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const page=await browser.newPage(),errors=[];
  let forwardingConfig=null,putCount=0,revisionRowVersion='1',setupRowVersion='1',generated=false,largePlan=false,capabilityChecks=0;
  const setup={schemaVersion:1,projectId:'fixture-project',scheme:business,sources:[{channelId:'channel-1',name:'装置一',vendor:'',protocolId:'iec104',nodeId:'',remoteAddress:'192.0.2.10',port:2404,commonAddress:1,stationTimeZone:'UTC',equipmentCode:'',equipmentName:'',category:'general',stationCode:'site',stationName:'',files:[{fileId:'file-1',name:'points.csv',format:'csv',sha256:'a'.repeat(64),headerRow:1,mapping:{},defaults:{},ioaStart:1,autoRecognize:business==='forward'}]}],drawings:[],resolutions:{}};
  page.on('pageerror',error=>errors.push(error.message));
  await page.route('**/api/**',async route=>{
    const request=route.request(),url=new URL(request.url());
    const common={schemaVersion:'1',projectId:'fixture-project'},forwardCommon={schemaVersion:1,projectId:'fixture-project'};
    if(url.pathname==='/api/v1/engineering/setup'&&request.method()==='GET')return route.fulfill({json:{...common,revisionId:'draft-1',projectName:'测试工程',projectRowVersion:'1',revisionRowVersion:setupRowVersion,setupRowVersion,pointCount:generated?2:0,nodeIds:['node1'],setup,generationCurrent:generated,generationInputCurrent:generated}});
    if(url.pathname==='/api/v1/engineering/setup'&&request.method()==='POST'){revisionRowVersion='2';setupRowVersion='2';return route.fulfill({json:{...common,revisionId:'draft-1',operationId:request.postDataJSON().operationId,action:'save',setupRowVersion:'2',revisionRowVersion:'2'}});}
    if(url.pathname==='/api/v1/engineering/plan')return route.fulfill({json:{...common,revisionId:'draft-1',revisionRowVersion:'2',setupRowVersion:'2',ready:process.env.POWERCOMM_TEST_ROW_LIMIT!=='1',issueCount:process.env.POWERCOMM_TEST_ROW_LIMIT==='1'?1:0,issues:process.env.POWERCOMM_TEST_ROW_LIMIT==='1'?[{code:'ROW_LIMIT',message:`本次全部点表超过 ${rowLimit} 行`,target:'sources',channelId:'channel-1',fileId:'file-1',row:rowLimit+1,field:'',resolutionKey:''}]:[],warnings:[],files:[{fileId:'file-1',channelId:'channel-1',sampleRows:[{row:2,plannedIoa:1,resultIoa:1},{row:3,plannedIoa:2,resultIoa:2}]}],candidates:largePlan?Array.from({length:4097},(_,i)=>({pointId:`p${i}`,name:`点${i}`,type:'single_point'})):[{pointId:'p1',name:'状态',type:'single_point'},{pointId:'p2',name:'温度',type:'analog'}],channels:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64)}});
    if(url.pathname==='/api/v1/draft-artifacts'){capabilityChecks++;return route.fulfill({json:{...common,revisionId:'draft-1',nodeId:'node1',revisionRowVersion:'2',bundlePreparationEnabled:false}});}
    if(url.pathname==='/api/v1/engineering/generate'){generated=true;revisionRowVersion='2';setupRowVersion='2';return route.fulfill({json:{...common,revisionId:'draft-1',operationId:request.postDataJSON().operationId,action:'generate',setupRowVersion:'2',revisionRowVersion:'2'}});}
    if(url.pathname==='/api/v1/screens/draft')return route.fulfill({json:{...forwardCommon,revisionId:'draft-1',revisionRowVersion:'2',screens:[]}});
    if(url.pathname==='/api/v1/draft-channels/list')return route.fulfill({json:{...common,revisionId:'draft-1',revisionRowVersion:'2',channels:[{channelId:'channel-1',nodeId:'node1',rowVersion:'1',role:'acquisition',protocolId:'iec104',enabled:true,iec104Client:{remoteAddress:'192.0.2.10',port:2404,commonAddress:1}}],nextAfterChannelId:null}});
    if(url.pathname==='/api/v1/forwarding/published')return route.fulfill({status:404,json:{message:'尚未发布'}});
    if(url.pathname==='/api/v1/forwarding/draft'&&request.method()==='GET')return route.fulfill({json:{...forwardCommon,revisionId:'draft-1',revisionRowVersion:'2',configurationRowVersion:'0',contentSha256:'b'.repeat(64),configuration:{schemaVersion:2,projectId:'fixture-project',destinations:[],mappings:[],iec104Ranges:[]}}});
    if(url.pathname==='/api/v1/forwarding/sources')return route.fulfill({json:{...forwardCommon,revisionId:'draft-1',revisionRowVersion:'2',nodes:[{nodeId:'node1'}],points:[{pointId:'p1',name:'状态',type:'single_point',unit:'',sourceStatus:'active',sources:[{bindingId:'in1',channelId:'channel-1',nodeId:'node1',enabled:true,ioa:1,typeId:1}]},{pointId:'p2',name:'温度',type:'analog',unit:'',sourceStatus:'active',sources:[{bindingId:'in2',channelId:'channel-1',nodeId:'node1',enabled:true,ioa:2,typeId:13}]}],nextAfterPointId:''}});
    if(url.pathname==='/api/v1/forwarding/draft'&&request.method()==='PUT'){putCount++;forwardingConfig=request.postDataJSON().configuration;return route.fulfill({json:{...forwardCommon,revisionId:'draft-1',operationId:request.postDataJSON().operationId,configurationRowVersion:'1',revisionRowVersion:'3',contentSha256:'c'.repeat(64),replayed:false}});}
    throw Error('unexpected request '+url.pathname);
  });
  await page.goto(`http://127.0.0.1:${server.address().port}/`);
  await page.getByRole('region',{name:'采集区域'}).waitFor();
  assert.equal(await page.getByText('大批量点表检查与候选提交').count(),0,'batch inspection is not exposed');
  assert.equal(await page.getByRole('region',{name:'转发区域'}).count(),0,'acquisition setup has no forwarding form');
  assert.equal(await page.getByRole('region',{name:/采集来源/}).count(),1,'one acquisition card by default');
  await page.getByRole('button',{name:'＋ 添加采集通道'}).click();
  assert.equal(await page.getByRole('region',{name:/采集来源/}).count(),2);
  await page.getByRole('region',{name:'采集来源 2'}).getByRole('button',{name:'移除采集通道'}).click();
  await page.getByRole('button',{name:'发布',exact:true}).first().click();
  if(process.env.POWERCOMM_TEST_ROW_LIMIT==='1'){
    await page.getByText(`采集资料已保存；点表数据行总数超过 ${rowLimit} 行，请减少数据后重试，本次未生成或发布。`).waitFor();
    assert.equal(generated,false,'oversized inputs are not generated');
    assert.equal(await page.locator('#publish-intent').innerText(),'','oversized inputs are not published');
    assert.deepEqual(errors,[]);
    console.log('PASS: oversized acquisition inputs report limit without generating or publishing');
    return;
  }
  await page.getByText(/已保存采集草稿/).waitFor();
  assert.equal(generated,true,'acquisition draft generated');
  await page.waitForFunction(()=>document.querySelector('#publish-intent').textContent==='draft-1');
  assert.equal(putCount,0,'acquisition setup does not write forwarding configuration');
  assert.equal(forwardingConfig,null);
  assert.deepEqual(errors,[]);
  console.log('PASS: acquisition-first setup, add/remove acquisition card, no forwarding write');
 }finally{await browser?.close();if(server)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
