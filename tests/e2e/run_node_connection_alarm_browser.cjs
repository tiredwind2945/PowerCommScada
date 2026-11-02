// Isolated official AlarmRuntime component; controlled API, no field/database.
const {chromium}=require('playwright');const assert=require('node:assert/strict');
(async()=>{
 const browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
 try{
  const page=await browser.newPage({viewport:{width:1400,height:1000}}),errors=[],requests=[];
  page.on('pageerror',e=>errors.push(e.message));
  const rule={schemaVersion:6,projectId:'p',configRevision:'r',nodeId:'node',pointId:'point',bindingId:'binding',channelId:'channel',ruleId:'connection',ruleVersion:'v1',kind:'nodeConnectionLost',booleanValue:true,doublePointValue:'on',threshold:0,hysteresis:0,activationDelayMillis:1000,recoveryDelayMillis:0,severity:'warning',guidance:'核对节点传输连接，不能推定现场设备故障'};
  const evidence={schemaVersion:1,runtimeId:'runtime',sessionEpoch:'7',connected:false,observedTime:{seconds:'100',nanos:0},disconnectReason:'transport_disconnected'};
  const identity={projectId:'p',nodeId:'node',instanceId:'runtime',configRevision:'r',streamId:'node-connection'};
  let state={rowVersion:'3',active:true,acknowledged:false,synchronized:true,indeterminate:false,occurrenceId:'occurrence',acknowledgedBy:'',acknowledgementId:'',acknowledgedTime:null,identity,lastSequence:'7',lastPoint:null,pendingActive:null,pendingSince:null,connection:evidence};
  const transition={transitionId:'transition',occurrenceId:'occurrence',projectId:'p',ruleId:'connection',ruleVersion:'v1',configRevision:'r',pointId:'point',kind:'activated',inputId:'node-connection-delay',operatorId:'',sequence:'7',identity,point:null,processedTime:{seconds:'101',nanos:0},connection:evidence};
  await page.route('**/api/v1/alarms/states?**',route=>route.fulfill({json:{schemaVersion:1,projectId:'p',configRevision:'r',states:[{rule,state}]}}));
  await page.route('**/api/v1/alarms/events?**',route=>route.fulfill({json:{schemaVersion:1,projectId:'p',configRevision:'r',events:[{ordinal:'1',transition}],nextAfterOrdinal:null}}));
  await page.route('**/api/v1/alarms/ack',async route=>{
   const body=route.request().postDataJSON();requests.push(body);assert.equal(body.expectedRowVersion,'3');assert.equal(body.ruleId,'connection');
   state={...state,rowVersion:'4',acknowledged:true,acknowledgedBy:'operator',acknowledgementId:body.acknowledgementId,acknowledgedTime:{seconds:'102',nanos:0}};
   await route.fulfill({json:{schemaVersion:1,projectId:'p',configRevision:'r',record:{rule,state}}});
  });
  await page.goto(process.argv[2]);const rows=page.locator('#alarm-current-state-rows');
  await rows.getByText('Forward节点连接中断',{exact:false}).waitFor();assert.match(await rows.innerText(),/活动 · 未确认/);
  await rows.getByRole('button',{name:'记录',exact:true}).click();await page.getByRole('heading',{name:'connection 当前规则转换记录'}).waitFor();
  await rows.getByRole('button',{name:'确认',exact:true}).click();await page.waitForFunction(()=>document.querySelector('#alarm-current-state-rows')?.textContent.includes('已确认'));
  assert.equal(state.active,true);assert.equal(requests.length,1);
  state={...state,rowVersion:'5',active:false,lastSequence:'8',connection:{...evidence,connected:true,sessionEpoch:'8',disconnectReason:'',observedTime:{seconds:'103',nanos:0}}};
  await page.getByRole('button',{name:'刷新状态',exact:true}).click();await page.waitForFunction(()=>document.querySelector('#alarm-current-state-rows')?.textContent.includes('已恢复 · 已确认'));
  await page.screenshot({path:'/tmp/node-connection-alarm.png',fullPage:true});assert.deepEqual(errors,[]);
  console.log('PASS: official runtime connection occurrence/null point, immutable record view, independent acknowledgement and recovery; controlled API only');
 }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exit(1);});
