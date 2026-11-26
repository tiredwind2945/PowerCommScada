const {chromium}=require('playwright');const assert=require('node:assert/strict');
(async()=>{
 const browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
 try{
  const page=await browser.newPage({viewport:{width:1400,height:1000}}),errors=[],sent=[];
  page.on('pageerror',error=>errors.push(error.message));
  let states,mode='success',calls=0;
  await page.route('**/api/v1/alarms/states?**',async route=>{
   if(!states){const response=await route.fetch(),body=await response.json(),base=body.states[0];states=[1,2,3].map(id=>({...structuredClone(base),rule:{...base.rule,ruleId:`alarm-${id}`,pointId:`point-${id}`},state:{...base.state,active:id!==1,occurrenceId:id===1?'':`occ-${id}`,synchronized:id!==3,indeterminate:id===3}}));}
   await route.fulfill({json:{schemaVersion:1,projectId:'p',configRevision:'r',states}});
  });
  await page.route('**/api/v2/alarms/shelve',async route=>{
   const body=route.request().postDataJSON();sent.push(body);calls++;
   if(mode==='conflict'&&calls===2)return route.fulfill({status:409,json:{message:'模拟版本冲突'}});
   const item=states.find(item=>item.rule.ruleId===body.ruleId);
   assert.equal(body.expectedRowVersion,item.state.rowVersion);assert.equal(body.scope,'rule');assert.equal(body.occurrenceId,body.ruleId);
   const seconds=Math.floor(Date.now()/1000);
   item.state={...item.state,rowVersion:String(Number(item.state.rowVersion)+1),shelvingActive:body.durationSeconds>0,shelving:{scope:'rule',occurrenceId:body.ruleId,operationId:body.acknowledgementId,operatorId:'fixture-user',reason:body.reason,time:{seconds:String(seconds),nanos:0},until:{seconds:String(seconds+body.durationSeconds),nanos:0}}};
   await route.fulfill({json:{schemaVersion:1,projectId:'p',configRevision:'r',record:item}});
  });
  await page.goto(process.argv[2]);await page.getByText('批量确认与检修',{exact:true}).click();await page.getByRole('button',{name:'批量检修当前筛选（3）',exact:true}).waitFor();
  await page.getByRole('button',{name:'批量检修当前筛选（3）',exact:true}).click();
  await page.getByLabel('批量检修原因',{exact:true}).fill('计划检修');await page.getByRole('button',{name:'核对检修清单',exact:true}).click();
  await page.getByText('清单包含待同步或不确定规则，请刷新或调整筛选。',{exact:true}).waitFor();assert.equal(sent.length,0);
  await page.getByLabel('判定状态筛选',{exact:true}).selectOption('true');assert.equal(await page.getByRole('region',{name:'批量检修清单',exact:true}).count(),0);
  async function prepare(name,reason){await page.getByRole('button',{name,exact:true}).click();await page.getByLabel('批量检修原因',{exact:true}).fill(reason);await page.getByRole('button',{name:'核对检修清单',exact:true}).click();}
  await prepare('批量检修当前筛选（2）','站内设备计划检修');assert.equal(sent.length,0);
  await page.getByRole('button',{name:'执行检修清单',exact:true}).click();
  await page.getByText('批量检修已停止或完成：已生效 2 / 2 条。未成功项须刷新核验，不自动重试。',{exact:true}).waitFor();
  assert.equal(sent.length,2);assert.equal(new Set(sent.map(body=>body.acknowledgementId)).size,2);assert.equal(states[0].state.occurrenceId,'');assert.equal(states[1].state.acknowledged,false);
  await page.screenshot({path:'/tmp/alarm-batch-maintenance.png',fullPage:true});
  mode='conflict';calls=0;
  await prepare('批量解除检修（2）','检修完成');await page.getByRole('button',{name:'执行检修清单',exact:true}).click();
  const report=page.getByRole('region',{name:'批量检修结果',exact:true});await report.getByText('alarm-2：请求被拒绝',{exact:true}).waitFor();
  assert.equal(sent.length,4);assert.equal(sent[2].durationSeconds,0);assert.equal(states[0].state.shelvingActive,false);assert.equal(states[1].state.shelvingActive,true);
  assert.equal(await page.getByRole('button',{name:/批量检修当前筛选/}).isDisabled(),true);
  assert.deepEqual(errors,[]);console.log('PASS: normal-rule maintenance, stale rejection, frozen review, scoped requests, partial release and mandatory refresh');
 }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exit(1);});
