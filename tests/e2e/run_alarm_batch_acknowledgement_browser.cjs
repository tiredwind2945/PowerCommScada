// Use the production AlarmRuntime host from preview_alarm_history_export.mjs.
const {chromium}=require('playwright');const assert=require('node:assert/strict');
(async()=>{const browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});try{
 const page=await browser.newPage({viewport:{width:1400,height:1000}}),errors=[],calls=[];
 page.on('pageerror',error=>errors.push(error.message));
 let records,mode='conflict';
 await page.route('**/api/v1/alarms/states?*',async route=>{
  if(!records){const original=await (await route.fetch()).json();records=[1,2,3].map(index=>({rule:{...original.states[0].rule,ruleId:`alarm-${index}`,pointId:`point-${index}`},state:{...original.states[0].state,occurrenceId:`occ-${index}`}}));}
  await route.fulfill({json:{schemaVersion:1,projectId:'p',configRevision:'r',states:records}});
 });
 await page.route('**/api/v1/alarms/ack',async route=>{
  const body=route.request().postDataJSON();calls.push(body);
  if(mode==='conflict'&&body.ruleId==='alarm-2')return route.fulfill({status:409,json:{message:'测试：发生版本已变化'}});
  if(mode==='denied')return route.fulfill({status:403,json:{message:'测试：确认权限已撤销'}});
  const record=records.find(item=>item.rule.ruleId===body.ruleId);assert.equal(record.state.occurrenceId,body.occurrenceId);assert.equal(record.state.rowVersion,body.expectedRowVersion);
  record.state={...record.state,rowVersion:String(Number(record.state.rowVersion)+1),acknowledged:true,acknowledgementId:body.acknowledgementId,acknowledgedBy:'fixture-user'};
  await route.fulfill({json:{schemaVersion:1,projectId:'p',configRevision:'r',record}});
 });
 await page.goto(process.argv[2]);await page.getByText('批量确认与检修',{exact:true}).click();
 await page.getByRole('button',{name:'批量确认当前筛选（3）',exact:true}).click();
 await page.getByRole('region',{name:'批量确认清单'}).waitFor();assert.equal(calls.length,0);
 await page.getByRole('button',{name:'取消批量确认',exact:true}).click();assert.equal(calls.length,0);
 await page.getByRole('button',{name:'批量确认当前筛选（3）',exact:true}).click();
 await page.getByLabel('活动状态筛选',{exact:true}).selectOption('true');
 await page.getByRole('region',{name:'批量确认清单'}).waitFor({state:'detached'});
 await page.getByRole('button',{name:'批量确认当前筛选（3）',exact:true}).click();
 await page.getByRole('button',{name:'确认清单中的发生',exact:true}).click();
 const results=page.getByRole('region',{name:'批量确认结果'});await results.waitFor();
 assert.deepEqual(calls.map(item=>item.ruleId),['alarm-1','alarm-2']);
 assert.match(await results.innerText(),/alarm-1.*已确认/);assert.match(await results.innerText(),/alarm-2.*请求被拒绝/);assert.match(await results.innerText(),/alarm-3.*未提交/);
 assert.equal(await page.getByRole('button',{name:'批量确认当前筛选（2）',exact:true}).isDisabled(),true);
 await page.screenshot({path:'/tmp/alarm-batch-acknowledgement.png',fullPage:true});
 mode='success';await page.getByRole('button',{name:'刷新状态',exact:true}).click();
 await page.getByRole('button',{name:'批量确认当前筛选（2）',exact:true}).click();await page.getByRole('button',{name:'确认清单中的发生',exact:true}).click();
 await results.waitFor();assert.match(await results.innerText(),/alarm-3.*已确认/);assert.equal(calls.length,4);
 assert.equal(calls[1].acknowledgementId,calls[2].acknowledgementId);
 records[2].state={...records[2].state,acknowledged:false,occurrenceId:'occ-new',rowVersion:'4'};mode='denied';
 await page.getByRole('button',{name:'刷新状态',exact:true}).click();await page.getByRole('button',{name:'批量确认当前筛选（1）',exact:true}).click();await page.getByRole('button',{name:'确认清单中的发生',exact:true}).click();
 await page.waitForFunction(()=>document.querySelector('#alarm-current-state-rows').children.length===0);
 assert.equal(await results.count(),0);assert.equal(calls.length,5);assert.deepEqual(errors,[]);
 console.log('PASS: reviewed/cancelled list, filter invalidation, partial conflict stop, explicit retry, revoked scope cleanup');
}finally{await browser.close();}})().catch(error=>{console.error(error);process.exit(1);});
