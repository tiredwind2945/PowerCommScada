const {chromium}=require('playwright'),assert=require('node:assert/strict'),fs=require('node:fs');
(async()=>{
 const fixture=JSON.parse(fs.readFileSync('tests/fixtures/channel-connection-alarm.json','utf8'));
 let rule=structuredClone(fixture.rule),state=structuredClone(fixture.state),saved=null,denied=false;
 const browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
 try{
  const page=await browser.newPage({viewport:{width:1650,height:1250}}),errors=[];page.on('pageerror',e=>errors.push(e.message));
  await page.route('**/api/v1/alarms/draft**',async route=>{
   if(route.request().method()==='PUT'){saved=route.request().postDataJSON();rule=structuredClone(saved.rule);return route.fulfill({json:{schemaVersion:1,projectId:'project',revisionId:'revision',revisionRowVersion:'2',record:{rule,enabled:true,rowVersion:'2'}}});}
   return route.fulfill({json:{schemaVersion:1,projectId:'project',revisionId:'revision',revisionRowVersion:'1',rules:[{rule,enabled:true,rowVersion:'1'}]}});
  });
  await page.route('**/api/v1/alarms/states?**',async route=>{
   if(denied)return route.fulfill({status:403,json:{error:{code:'FORBIDDEN',message:'权限已撤销'}}});
   const channelState={schemaVersion:1,status:'unknown',reason:'not_observed',evidence:null,receivedTime:null,validForMillis:0};
   return route.fulfill({json:{schemaVersion:1,projectId:'project',configRevision:'revision',states:[{rule,state,channelState}]}});
  });
  await page.goto(process.argv[2]);const editor=page.locator('#fixture-editor'),runtime=page.locator('#fixture-runtime'),rows=runtime.locator('#alarm-current-state-rows');
  await editor.getByRole('button',{name:'查看 / 编辑',exact:true}).click();
  await editor.getByText(/同一会话、通道代次内先就绪再明确断开/).waitFor();
  assert.equal(await editor.getByLabel('自动抑制条件规则').count(),0);
  const guidance=editor.locator('textarea');await guidance.fill('核查设备电源与采集通道');
  await editor.getByRole('button',{name:'保存草稿',exact:true}).click();
  await page.waitForFunction(()=>Array.from(document.querySelectorAll('#fixture-editor p')).some(p=>p.textContent.includes('草稿已保存')));
  assert.ok(saved);assert.equal(saved.rule.schemaVersion,9);assert.equal(saved.rule.kind,'channelConnectionLost');assert.equal(saved.rule.recoveryDelayMillis,0);assert.equal(saved.expectedRevisionRowVersion,'1');
  // Display committed evidence independently of unavailable current observations.
  await rows.getByText('采集通道：状态未知（尚无可信观测）',{exact:true}).waitFor();
  await rows.getByText('原通道告警证据：通信连接已断开',{exact:true}).click();
  assert.match(await rows.innerText(),/9007199254740993/);assert.match(await rows.innerText(),/9007199254740995/);assert.match(await rows.innerText(),/123456789/);
  assert.match(await rows.innerText(),/活动/);assert.match(await rows.innerText(),/未确认/);
  await rows.screenshot({path:'/tmp/channel-alarm-current.png'});
  state={...state,synchronized:false,indeterminate:true,acknowledged:true,acknowledgedBy:'operator',acknowledgementId:'ack',acknowledgedTime:{seconds:'102',nanos:0}};
  await runtime.getByRole('button',{name:'刷新状态',exact:true}).click();
  await page.waitForFunction(()=>document.querySelector('#alarm-current-state-rows')?.innerText.includes('operator'));assert.match(await rows.innerText(),/活动/);assert.match(await rows.innerText(),/不确定|待同步/);
  state={...state,active:false,synchronized:true,indeterminate:false,lastSequence:'9007199254740994',connection:{...state.connection,connected:true,disconnectReason:'',channel:{...state.connection.channel,sequence:'9007199254740994',channel:{...state.connection.channel.channel,state:'running'}}}};
  await runtime.getByRole('button',{name:'刷新状态',exact:true}).click();
  await rows.getByText(/原通道告警证据：协议运行就绪/).waitFor();assert.match(await rows.innerText(),/operator/);assert.match(await rows.innerText(),/恢复|正常/);
  await rows.screenshot({path:'/tmp/channel-alarm-recovered.png'});
  denied=true;await runtime.getByRole('button',{name:'刷新状态',exact:true}).click();await rows.waitFor({state:'hidden'});
  assert.equal(await rows.locator('details').count(),0);assert.deepEqual(errors,[]);
  console.log('PASS: production engineering saves v9 channel rule; runtime retains original typed evidence through unknown, confirmation and recovery; revocation clears proof; controlled API only');
 }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exit(1);});
