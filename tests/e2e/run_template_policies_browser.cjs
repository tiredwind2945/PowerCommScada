// Isolated Chrome against production components, intercepted API responses only.
const {chromium}=require('playwright'),assert=require('node:assert/strict');
(async()=>{
 const {templatePolicyFixture}=await import('../fixtures/template-policy.mjs'),f=templatePolicyFixture(),state=f.state;
 let behavior='success';const writes=[],errors=[];
 const browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
 try{
 const page=await browser.newPage({viewport:{width:1440,height:1100}});page.on('pageerror',e=>errors.push(e.message));
 const envelope=()=>({schemaVersion:1,projectId:f.context.projectId,revisionId:'draft',revisionRowVersion:state.version});
 const pointWire=()=>({schemaVersion:'1',projectId:f.context.projectId,revisionId:'draft',pointId:state.point.id,name:state.point.name,type:state.point.type,unit:state.point.unit,rowVersion:state.point.rowVersion,iec104Inputs:state.point.inputs,historyPolicy:state.point.historyPolicy});
 await page.route('**/api/**',async route=>{
  const req=route.request(),url=new URL(req.url()),path=url.pathname;
  if(req.method()==='GET'){
   if(path==='/api/v1/equipment/draft')return route.fulfill({json:{...envelope(),rowVersion:'2',directory:state.directory}});
   if(path==='/api/v1/alarms/draft')return route.fulfill({json:{...envelope(),rules:state.rules}});
   if(path==='/api/v1/draft-points/list')return route.fulfill({json:{...envelope(),schemaVersion:'1',points:[pointWire()],nextAfterPointId:null}});
   if(path==='/api/v1/draft-channels/list')return route.fulfill({json:{...envelope(),schemaVersion:'1',channels:[{channelId:state.channel.id,nodeId:state.channel.nodeId,protocolId:'iec104',role:'acquisition',enabled:true,rowVersion:'1',iec104Client:state.channel.settings}],nextAfterChannelId:null}});
  }
  if(req.method()==='PUT'&&['/api/v1/alarms/draft','/api/v1/draft-points'].includes(path)){
   const body=req.postDataJSON();writes.push({path,body});assert.equal(body.expectedRevisionRowVersion,state.version);assert.equal(req.headers()['x-csrf-token'],'fixture');
   if(behavior==='unknown-uncommitted')return route.fulfill({status:503,json:{error:'fixture-unknown'}});
   let result;
   if(path.endsWith('/alarms/draft')){const record={rule:body.rule,enabled:body.enabled,rowVersion:String(BigInt(body.expectedRuleRowVersion)+1n)};state.rules=state.rules.filter(r=>r.rule.ruleId!==body.rule.ruleId).concat(record);result={...envelope(),record};}
   else{assert.deepEqual(body.iec104Inputs,state.point.inputs);assert.equal(body.name,state.point.name);state.point={...state.point,historyPolicy:body.historyPolicy,rowVersion:String(BigInt(body.expectedPointRowVersion)+1n)};result=pointWire();}
   state.version=String(BigInt(state.version)+1n);result.revisionRowVersion=state.version;
   if(behavior==='unknown-committed')return route.fulfill({status:503,json:{error:'fixture-unknown'}});
   return route.fulfill({json:result});
  }
  throw Error(`Unexpected fixture API ${req.method()} ${path}`);
 });
 await page.goto(process.argv[2]);const panel=page.getByRole('region',{name:'模板角色策略',exact:true});await panel.waitFor();
 const read=async()=>{await panel.getByRole('combobox',{name:'策略角色',exact:true}).selectOption('alarm');await panel.getByRole('button',{name:'读取角色策略',exact:true}).click();await panel.getByRole('button',{name:'新建角色告警',exact:true}).waitFor();};
 await page.getByRole('textbox',{name:'说明',exact:true}).fill('未保存目录');assert.equal(await panel.getByRole('button',{name:'读取角色策略',exact:true}).isDisabled(),true);
 await page.getByRole('button',{name:'放弃本地改动并读取最新目录',exact:true}).click();await read();
 await panel.getByRole('button',{name:'新建角色告警',exact:true}).click();
 await page.waitForFunction(el=>el.disabled,await page.getByRole('textbox',{name:'名称',exact:true}).first().elementHandle());assert.equal(await page.getByRole('button',{name:'刷新目录',exact:true}).isDisabled(),true);
 await panel.getByRole('combobox',{name:'模板告警条件'}).selectOption('booleanEquals');await panel.getByRole('combobox',{name:'模板告警触发原值'}).selectOption('true');await panel.getByRole('combobox',{name:'模板告警等级'}).selectOption('major');await panel.getByRole('button',{name:'预览本条策略变更',exact:true}).click();await panel.getByText('告警触发原值与模板角色有效极性不同，请明确核对。',{exact:true}).waitFor();assert.equal(writes.length,0);
 await panel.getByRole('combobox',{name:'模板告警触发原值'}).selectOption('false');await panel.getByRole('textbox',{name:'模板告警处置提示'}).fill('核对水浸现场');await panel.getByRole('button',{name:'预览本条策略变更',exact:true}).click();
 const save=panel.getByRole('button',{name:'确认保存本条策略草稿',exact:true}),confirm=panel.getByRole('checkbox',{name:'已核对来源、角色极性、参数及本次仅保存一条策略'});
 assert.equal(await save.isDisabled(),true);assert.equal(writes.length,0);await panel.screenshot({path:'/tmp/template-policy-alarm-preview.png'});
 await page.evaluate(()=>window.policyFixture.revoke());await panel.getByRole('combobox',{name:'策略角色',exact:true}).waitFor();assert.equal(await save.count(),0);assert.equal(writes.length,0);
 await read();await panel.getByRole('button',{name:'新建角色告警',exact:true}).click();await panel.getByRole('combobox',{name:'模板告警条件'}).selectOption('booleanEquals');await panel.getByRole('combobox',{name:'模板告警触发原值'}).selectOption('false');await panel.getByRole('combobox',{name:'模板告警等级'}).selectOption('major');await panel.getByRole('button',{name:'预览本条策略变更',exact:true}).click();await confirm.check();await save.click();
 await page.waitForFunction(()=>!Object.keys(sessionStorage).some(k=>k.startsWith('powercomm.template-policy.pending:')));await page.getByText('修订版本 6',{exact:false}).waitFor();
 assert.equal(writes.length,1);assert.equal(writes[0].body.rule.booleanValue,false);assert.equal(writes[0].body.rule.bindingId,'source-binding');
 // Commit happened, response was lost. Remount must reconcile, never replay.
 await read();await panel.getByRole('button',{name:'编辑角色历史策略',exact:true}).click();await panel.getByRole('spinbutton',{name:'历史周期（毫秒）'}).fill('1000');await panel.getByRole('button',{name:'预览本条策略变更',exact:true}).click();behavior='unknown-committed';await confirm.check();await save.click();await panel.getByRole('button',{name:'核对策略保存结果',exact:true}).waitFor();assert.equal(writes.length,2);
 await page.evaluate(()=>window.policyFixture.remount());await panel.getByRole('button',{name:'核对策略保存结果',exact:true}).click();await page.getByText('修订版本 7',{exact:false}).waitFor();await page.getByRole('button',{name:'水浸设备',exact:false}).click();assert.equal(writes.length,2);
 assert.equal(state.point.historyPolicy.periodicMillis,1000);assert.equal(state.directory.equipment[0].attributeValues[0].value,'9007199254740993');
 // If no commit is visible, remain pending. A later revision allows explicit acceptance only.
 await read();await panel.getByRole('button',{name:'编辑角色历史策略',exact:true}).click();await panel.getByRole('combobox',{name:'模板历史配置'}).selectOption('disable');await panel.getByRole('button',{name:'预览本条策略变更',exact:true}).click();behavior='unknown-uncommitted';await confirm.check();await save.click();await panel.getByRole('button',{name:'核对策略保存结果',exact:true}).click();await panel.getByText('尚未取得原保存的确定结果，请继续核验；不会自动重发。',{exact:true}).waitFor();assert.equal(writes.length,3);
 assert.equal(await panel.getByRole('button',{name:'接受当前草稿并结束核对',exact:true}).count(),0);state.version='8';await panel.getByRole('button',{name:'核对策略保存结果',exact:true}).click();await panel.getByRole('button',{name:'接受当前草稿并结束核对',exact:true}).waitFor();await panel.screenshot({path:'/tmp/template-policy-unknown.png'});await panel.getByRole('button',{name:'接受当前草稿并结束核对',exact:true}).click();await page.getByText('修订版本 8',{exact:false}).waitFor();assert.equal(writes.length,3);assert.equal(state.point.historyPolicy.periodicMillis,1000);
 await page.setViewportSize({width:720,height:1000});await read();await panel.screenshot({path:'/tmp/template-policy-mobile.png'});assert.deepEqual(errors,[]);
 console.log('PASS: production editor / dirty guards / explicit false polarity / frozen preview & epoch invalidation / individual alarm save / history-only save / unknown result remount read-back / no replay / explicit current-draft acceptance / stable identities; controlled API only');
 }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exit(1);});
