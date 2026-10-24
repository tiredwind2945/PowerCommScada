// Real Chrome, official components; controlled API, no identity/database joint claim.
const {chromium}=require('playwright'),assert=require('node:assert/strict');
(async()=>{
 const browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
 try{
  const page=await browser.newPage({viewport:{width:1440,height:1100}}),errors=[],saved=[];page.on('pageerror',e=>errors.push(e.message));
  const source={schemaVersion:3,projectId:'p',nodeId:'node',ruleId:'maintenance',ruleVersion:'v1',configRevision:'r',pointId:'maintenance-point',bindingId:'maintenance-binding',channelId:'channel',kind:'booleanEquals',booleanValue:true,doublePointValue:'on',threshold:0,hysteresis:0,activationDelayMillis:0,recoveryDelayMillis:0,severity:'warning',guidance:'检修信号'};
  const target={...source,ruleId:'target',pointId:'point',bindingId:'binding',guidance:'核对现场状态'};
  const runtime={...target,schemaVersion:7,inhibition:{ruleId:source.ruleId,pointId:source.pointId,bindingId:source.bindingId,channelId:source.channelId}};
  let status='suppressed',acknowledgements=0,state={rowVersion:'1',active:true,acknowledged:false,synchronized:true,indeterminate:false,occurrenceId:'occurrence'};
  await page.route('**/api/v1/alarms/draft**',async route=>{
   if(route.request().method()==='PUT'){
    const body=route.request().postDataJSON();saved.push(body);assert.equal(body.rule.schemaVersion,7);assert.deepEqual(body.rule.inhibition,runtime.inhibition);
    return route.fulfill({json:{schemaVersion:1,projectId:'p',revisionId:'r',revisionRowVersion:'5',record:{rule:body.rule,enabled:true,rowVersion:'2'}}});
   }
   return route.fulfill({json:{schemaVersion:1,projectId:'p',revisionId:'r',revisionRowVersion:'4',rules:[{rule:target,enabled:true,rowVersion:'1'},{rule:source,enabled:true,rowVersion:'1'}]}});
  });
  await page.route('**/api/v1/alarms/states?**',route=>route.fulfill({json:{schemaVersion:1,projectId:'p',configRevision:'r',states:[{rule:runtime,state,inhibitionStatus:status}]}}));
  await page.route('**/api/v1/alarms/ack',async route=>{
   const body=route.request().postDataJSON();assert.equal(body.expectedRowVersion,'1');acknowledgements++;
   state={...state,rowVersion:'2',acknowledged:true,acknowledgedBy:'operator',acknowledgementId:body.acknowledgementId};
   return route.fulfill({json:{schemaVersion:1,projectId:'p',configRevision:'r',record:{rule:runtime,state,inhibitionStatus:status}}});
  });
  await page.goto(process.argv[2]);const rows=page.locator('#alarm-current-state-rows');await rows.getByText('条件抑制中',{exact:true}).waitFor();
  const editor=page.getByRole('region',{name:'告警规则草稿'});
  await editor.getByRole('row').filter({hasText:'target'}).getByRole('button',{name:'查看 / 编辑'}).click();
  await editor.getByLabel('自动抑制条件规则',{exact:true}).selectOption('maintenance');
  await editor.getByRole('button',{name:'保存草稿',exact:true}).click();await editor.getByText('告警草稿已保存，发布后生效。',{exact:true}).waitFor();
  assert.equal(saved.length,1);
  status='unknown';await page.getByRole('button',{name:'刷新状态',exact:true}).click();await rows.getByText('抑制条件待核验，阻断提醒与自动动作',{exact:true}).waitFor();
  assert.match(await rows.innerText(),/活动 · 未确认/);
  await rows.getByRole('button',{name:'确认',exact:true}).click();await page.waitForFunction(()=>document.querySelector('#alarm-current-state-rows')?.textContent.includes('活动 · 已确认'));
  assert.equal(acknowledgements,1);assert.equal(state.active,true);
  status='allowed';await page.getByRole('button',{name:'刷新状态',exact:true}).click();await rows.getByText('条件已核验，当前放行',{exact:true}).waitFor();
  await page.screenshot({path:'/tmp/alarm-inhibition.png',fullPage:true});assert.deepEqual(errors,[]);
  console.log('PASS: v7 editor save, suppressed/unknown/allowed runtime projection and independent acknowledgement; controlled API only');
 }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exit(1);});
