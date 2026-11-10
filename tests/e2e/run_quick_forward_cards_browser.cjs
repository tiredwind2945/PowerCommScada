#!/usr/bin/env node
// Isolated React component browser fixture for the two card regions.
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
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'quick-forward-cards-'));
 let server,browser;
 try{
  const entry=path.join(dir,'entry.jsx');
  fs.writeFileSync(entry,`import React,{useState} from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import {ProjectSetup} from ${JSON.stringify(path.join(root,'web/workspaces/engineering/ProjectSetup.jsx'))};
function App(){const [pending,setPending]=useState(false),[committed,setCommitted]=useState('');return <><output id="pending">{String(pending)}</output><output id="committed">{committed}</output><ProjectSetup context={{business:'forward',visible:true,project:{projectId:'fixture-project',name:'测试工程',status:'pending_activation',rowVersion:'1'},revisionId:'draft-1',actorUserId:'fixture-user',epoch:1,csrfToken:'test',onPendingChange:setPending,onCommitted:info=>setCommitted(info.revisionId),onAdvanced:()=>{}}}/></>};createRoot(document.getElementById('root')).render(<App/>);`);
  await build({entryPoints:[entry],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},loader:{'.css':'empty','.svg':'text','.html':'text','.png':'dataurl'},logLevel:'silent'});
  server=http.createServer((req,res)=>{if(req.url==='/app.js'){res.setHeader('content-type','application/javascript');res.end(fs.readFileSync(path.join(dir,'app.js')));}else{res.setHeader('content-type','text/html');res.end('<div id="root"></div><script src="/app.js"></script>');}});
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const page=await browser.newPage(),errors=[];
  let forwardingConfig=null,putCount=0,revisionRowVersion='1',setupRowVersion='1',generated=false,largePlan=false,capabilityChecks=0;
  const setup={schemaVersion:1,projectId:'fixture-project',scheme:'forward',sources:[{channelId:'channel-1',name:'装置一',vendor:'',protocolId:'iec104',nodeId:'',remoteAddress:'192.0.2.10',port:2404,commonAddress:1,stationTimeZone:'UTC',equipmentCode:'',equipmentName:'',category:'general',stationCode:'site',stationName:'',files:[{fileId:'file-1',name:'points.csv',format:'csv',sha256:'a'.repeat(64),headerRow:1,mapping:{},defaults:{},ioaStart:1,autoRecognize:true}]}],drawings:[],resolutions:{}};
  page.on('pageerror',error=>errors.push(error.message));
  await page.route('**/api/**',async route=>{
    const request=route.request(),url=new URL(request.url());
    const common={schemaVersion:'1',projectId:'fixture-project'},forwardCommon={schemaVersion:1,projectId:'fixture-project'};
    if(url.pathname==='/api/v1/engineering/setup'&&request.method()==='GET')return route.fulfill({json:{...common,revisionId:'draft-1',projectName:'测试工程',projectRowVersion:'1',revisionRowVersion:setupRowVersion,setupRowVersion,pointCount:generated?2:0,nodeIds:['node1'],setup,generationCurrent:generated,generationInputCurrent:generated}});
    if(url.pathname==='/api/v1/engineering/setup'&&request.method()==='POST'){revisionRowVersion='2';setupRowVersion='2';return route.fulfill({json:{...common,revisionId:'draft-1',operationId:request.postDataJSON().operationId,action:'save',setupRowVersion:'2',revisionRowVersion:'2'}});}
    if(url.pathname==='/api/v1/engineering/plan')return route.fulfill({json:{...common,revisionId:'draft-1',revisionRowVersion:'2',setupRowVersion:'2',ready:true,issueCount:0,issues:[],warnings:[],files:[{fileId:'file-1',channelId:'channel-1',sampleRows:[{row:2,plannedIoa:1,resultIoa:1},{row:3,plannedIoa:2,resultIoa:2}]}],candidates:largePlan?Array.from({length:4097},(_,i)=>({pointId:`p${i}`,name:`点${i}`,type:'single_point'})):[{pointId:'p1',name:'状态',type:'single_point'},{pointId:'p2',name:'温度',type:'analog'}],channels:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64)}});
    if(url.pathname==='/api/v1/draft-artifacts'){capabilityChecks++;return route.fulfill({json:{...common,revisionId:'draft-1',nodeId:'node1',revisionRowVersion:'2',bundlePreparationEnabled:false}});}
    if(url.pathname==='/api/v1/engineering/generate'){generated=true;revisionRowVersion='2';setupRowVersion='2';return route.fulfill({json:{...common,revisionId:'draft-1',operationId:request.postDataJSON().operationId,action:'generate',setupRowVersion:'2',revisionRowVersion:'2'}});}
    if(url.pathname==='/api/v1/draft-channels/list')return route.fulfill({json:{...common,revisionId:'draft-1',revisionRowVersion:'2',channels:[{channelId:'channel-1',nodeId:'node1',rowVersion:'1',role:'acquisition',protocolId:'iec104',enabled:true,iec104Client:{remoteAddress:'192.0.2.10',port:2404,commonAddress:1}}],nextAfterChannelId:null}});
    if(url.pathname==='/api/v1/forwarding/published')return route.fulfill({status:404,json:{message:'尚未发布'}});
    if(url.pathname==='/api/v1/forwarding/draft'&&request.method()==='GET')return route.fulfill({json:{...forwardCommon,revisionId:'draft-1',revisionRowVersion:'2',configurationRowVersion:'0',contentSha256:'b'.repeat(64),configuration:{schemaVersion:2,projectId:'fixture-project',destinations:[],mappings:[],iec104Ranges:[]}}});
    if(url.pathname==='/api/v1/forwarding/sources')return route.fulfill({json:{...forwardCommon,revisionId:'draft-1',revisionRowVersion:'2',nodes:[{nodeId:'node1'}],points:[{pointId:'p1',name:'状态',type:'single_point',unit:'',sourceStatus:'active',sources:[{bindingId:'in1',channelId:'channel-1',nodeId:'node1',enabled:true,ioa:1,typeId:1}]},{pointId:'p2',name:'温度',type:'analog',unit:'',sourceStatus:'active',sources:[{bindingId:'in2',channelId:'channel-1',nodeId:'node1',enabled:true,ioa:2,typeId:13}]}],nextAfterPointId:''}});
    if(url.pathname==='/api/v1/forwarding/draft'&&request.method()==='PUT'){putCount++;forwardingConfig=request.postDataJSON().configuration;return route.fulfill({json:{...forwardCommon,revisionId:'draft-1',operationId:request.postDataJSON().operationId,configurationRowVersion:'1',revisionRowVersion:'3',contentSha256:'c'.repeat(64),replayed:false}});}
    throw Error('unexpected request '+url.pathname);
  });
  await page.goto(`http://127.0.0.1:${server.address().port}/`);
  await page.getByRole('region',{name:'采集区域'}).waitFor();
  await page.getByRole('region',{name:'转发区域'}).waitFor();
  assert.equal(await page.getByRole('region',{name:/采集来源/}).count(),1,'one acquisition card by default');
  assert.equal(await page.getByRole('region',{name:/转发目标/}).count(),1,'one forwarding card by default');
  const firstForwarding = page.getByRole('region',{name:'转发目标 1'});
  const firstForwardingText = await firstForwarding.innerText();
  assert.ok(firstForwardingText.indexOf('转发映射') >= 0 && firstForwardingText.indexOf('转发映射') < firstForwardingText.indexOf('转发目标'), 'mapping summary is above the target connection');
  await firstForwarding.getByText('尚未生成采集点').waitFor();
  assert.equal(await page.locator('.ps-advanced-batch').count(),0,'advanced batch section is removed from acquisition/forwarding');
  assert.equal(await page.getByRole('button',{name:/调整映射/}).count(),0,'detailed mapping editor entry is removed');
  assert.equal(await page.getByText(/批量采集|批量导入/).count(),0,'batch import entry is removed');
  await page.getByRole('button',{name:'＋ 添加采集通道'}).click();
  assert.equal(await page.getByRole('region',{name:/采集来源/}).count(),2,'plus adds an acquisition card');
  await page.getByRole('region',{name:'采集来源 2'}).getByRole('button',{name:'移除采集通道'}).click();
  assert.equal(await page.getByRole('region',{name:/采集来源/}).count(),1,'removing returns to one acquisition card');
  await page.getByRole('button',{name:'＋ 添加转发目标'}).click();
  assert.equal(await page.getByRole('region',{name:/转发目标/}).count(),2,'plus adds a forwarding card');
  await page.getByRole('region',{name:'转发目标 1'}).getByLabel('转发目标 1 接收端 IP 地址').fill('192.0.2.20');
  await page.getByRole('region',{name:'转发目标 2'}).getByLabel('转发目标 2 接收端 IP 地址').fill('192.0.2.21');
  await page.getByRole('button',{name:'发布',exact:true}).first().click();
  await page.getByText(/已保存 4 条转发映射（2 个目标）/).waitFor();
  await page.getByRole('region',{name:'转发目标 1'}).getByText(/已保存/).waitFor();
  await page.getByText('已映射 2 条').first().waitFor();
  assert.equal(await page.getByText('已映射 2 条').count(),2,'each target shows its own mapping count');
  assert.equal(forwardingConfig.destinations.length,2);
  assert.deepEqual(forwardingConfig.destinations.map(d=>d.udpSender.remoteAddress),['192.0.2.20','192.0.2.21']);
  assert.equal(forwardingConfig.mappings.length,4);
  assert.equal(forwardingConfig.schemaVersion,2);
  assert.deepEqual(errors,[]);
  // A blank default forwarding card means acquisition only; it must not create
  // or overwrite any forwarding target.
  forwardingConfig=null;putCount=0;revisionRowVersion='1';setupRowVersion='1';generated=false;
  await page.reload();
  await page.getByRole('region',{name:'转发区域'}).waitFor();
  assert.equal(await page.getByRole('region',{name:/转发目标/}).count(),1,'blank forwarding card is present by default');
  await page.getByRole('button',{name:'发布',exact:true}).first().click();
  await page.getByText(/本次未配置转发目标/).waitFor();
  assert.equal(putCount,0,'blank forwarding card does not write a forwarding target');
  assert.equal(forwardingConfig,null);
  assert.deepEqual(errors,[]);
  await page.reload();
  await page.getByText(/已保存草稿中 1 个遥测点未填写单位/).waitFor();
  await page.getByText('查看已保存草稿点表 · 2 个点位').click();
  await page.getByText(/1 个遥测点未填写单位，不计入映射异常/).waitFor();
  largePlan=true;generated=false;revisionRowVersion='1';setupRowVersion='1';await page.reload();
  await page.getByRole('region',{name:'采集区域'}).waitFor();
  await page.getByRole('button',{name:'发布',exact:true}).first().click();
  await page.getByText(/本次未配置转发目标/).waitFor();
  assert.equal(generated,true,'large point lists generate without a partition-publication preflight');
  assert.equal(capabilityChecks,0,'point count does not select publication mode in the form');
  assert.deepEqual(errors,[]);
  console.log('PASS: two card regions, add/remove cards, multiple forwarding targets, blank card acquisition-only, no batch import');
 }finally{await browser?.close();if(server)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
