// Official components with controlled API in real Chrome; no device/database joint claim.
const {chromium}=require('playwright'),assert=require('node:assert/strict');
(async()=>{
 const fixture=await import('../../web/tests/fixtures/alarm-cross-point.mjs');
 const browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
 try{
  const page=await browser.newPage({viewport:{width:1440,height:1100}}),errors=[],saves=[];page.on('pageerror',error=>errors.push(error.message));
  let record=structuredClone(fixture.record),acks=0;const draft={...fixture.a,ruleId:'combined'};
  await page.route('**/api/v1/alarms/draft**',async route=>{
   if(route.request().method()==='PUT'){
    const body=route.request().postDataJSON();saves.push(body);assert.equal(body.rule.schemaVersion,8);assert.equal(body.rule.inputs.length,2);assert.equal(body.rule.combination,'all');
    return route.fulfill({json:{schemaVersion:1,projectId:'p',revisionId:'r',revisionRowVersion:'5',record:{rule:body.rule,enabled:true,rowVersion:'2'}}});
   }
   return route.fulfill({json:{schemaVersion:1,projectId:'p',revisionId:'r',revisionRowVersion:'4',rules:[{rule:draft,enabled:true,rowVersion:'1'},{rule:fixture.a,enabled:true,rowVersion:'1'},{rule:fixture.b,enabled:true,rowVersion:'1'}]}});
  });
  await page.route('**/api/v1/alarms/states?**',route=>route.fulfill({json:{schemaVersion:1,projectId:'p',configRevision:'r',states:[record]}}));
  await page.route('**/api/v1/alarms/events?**',route=>route.fulfill({json:{schemaVersion:1,projectId:'p',configRevision:'r',events:[{ordinal:'1',transition:fixture.transition}],nextAfterOrdinal:null}}));
  await page.route('**/api/v1/alarms/ack',async route=>{
   const body=route.request().postDataJSON();assert.equal(body.expectedRowVersion,'3');acks++;
   record={...record,state:{...record.state,rowVersion:'4',acknowledged:true,acknowledgedBy:'operator',acknowledgementId:body.acknowledgementId,acknowledgedTime:{seconds:'103',nanos:0}}};
   return route.fulfill({json:{schemaVersion:1,projectId:'p',configRevision:'r',record}});
  });
  await page.goto(process.argv[2]);const rows=page.locator('#alarm-current-state-rows');await rows.getByText('跨点规则组合',{exact:false}).waitFor();
  const editor=page.getByRole('region',{name:'告警规则草稿'});await editor.getByRole('row').filter({hasText:'combined'}).getByRole('button',{name:'查看 / 编辑'}).click();
  await editor.getByRole('combobox').filter({has:page.locator('option[value="crossPoint"]')}).selectOption('crossPoint');
  await editor.getByRole('checkbox',{name:'组合条件 a',exact:true}).check();await editor.getByRole('checkbox',{name:'组合条件 b',exact:true}).check();
  await editor.getByRole('button',{name:'保存草稿',exact:true}).click();await editor.getByText('告警草稿已保存，发布后生效。',{exact:true}).waitFor();assert.equal(saves.length,1);
  await rows.getByText('查看 2 项组合证据',{exact:true}).click();assert.match(await rows.innerText(),/9007199254740993/);assert.match(await rows.innerText(),/实际触发来源：b/);
  await rows.getByRole('button',{name:'确认',exact:true}).click();await page.waitForFunction(()=>document.querySelector('#alarm-current-state-rows')?.textContent.includes('活动 · 已确认'));assert.equal(acks,1);
  record=structuredClone(record);record.state.composite.inputs[1].state.lastPoint.quality.validity='bad';record.state.composite.inputs[1].state.indeterminate=true;record.state.indeterminate=true;
  await page.getByRole('button',{name:'刷新状态',exact:true}).click();await page.waitForFunction(()=>document.querySelector('#alarm-current-state-rows')?.textContent.includes('判定不确定'));assert.equal(record.state.active,true);
  await rows.getByRole('button',{name:'记录',exact:true}).click();await page.getByRole('heading',{name:'combined 当前规则转换记录',exact:true}).waitFor();
  await page.screenshot({path:'/tmp/alarm-cross-point.png',fullPage:true});assert.deepEqual(errors,[]);
  console.log('PASS: official cross-point editor save, integer evidence, independent acknowledgement, unknown quality and historical proof; controlled API only');
 }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exit(1);});
