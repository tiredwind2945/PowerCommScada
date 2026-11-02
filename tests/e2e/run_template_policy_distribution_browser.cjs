// Official engineering component in isolated Chrome; controlled API only.
const {chromium}=require('playwright'),assert=require('node:assert/strict');
(async()=>{
 const {templatePolicyDistributionFixture}=await import('../fixtures/template-policy-distribution.mjs');let f=templatePolicyDistributionFixture(),state=f.state,behavior='ok',attempts=[];const errors=[];
 const browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
 try{
  const page=await browser.newPage({viewport:{width:1440,height:1300}});page.on('pageerror',e=>errors.push(e.message));page.on('dialog',d=>d.accept());
  const envelope=()=>({schemaVersion:1,projectId:f.context.projectId,revisionId:'draft',revisionRowVersion:state.version});
  const pointWire=p=>({schemaVersion:'1',projectId:f.context.projectId,revisionId:'draft',pointId:p.id,name:p.name,type:p.type,unit:p.unit,rowVersion:p.rowVersion,iec104Inputs:p.inputs,historyPolicy:p.historyPolicy});
  await page.route('**/api/**',async route=>{
   const req=route.request(),path=new URL(req.url()).pathname;
   if(req.method()==='GET'){
    if(path==='/api/v1/equipment/draft')return route.fulfill({json:{...envelope(),rowVersion:'2',directory:state.directory}});
    if(path==='/api/v1/alarms/draft')return route.fulfill({json:{...envelope(),rules:state.rules}});
    if(path==='/api/v1/draft-points/list'){
     if(behavior==='revokeAfterFirst'&&attempts.length)return route.fulfill({status:403,json:{error:'revoked'}});
     return route.fulfill({json:{...envelope(),schemaVersion:'1',points:f.allPoints().map(pointWire),nextAfterPointId:null}});
    }
    if(path==='/api/v1/draft-channels/list')return route.fulfill({json:{...envelope(),schemaVersion:'1',channels:[{channelId:state.channel.id,nodeId:state.channel.nodeId,protocolId:'iec104',role:'acquisition',enabled:true,rowVersion:'1',iec104Client:state.channel.settings}],nextAfterChannelId:null}});
   }
   if(req.method()==='PUT'&&['/api/v1/alarms/draft','/api/v1/draft-points'].includes(path)){
    const body=req.postDataJSON();attempts.push(body);assert.equal(body.expectedRevisionRowVersion,state.version);assert.equal(req.headers()['x-csrf-token'],'fixture');
    if(attempts.length===2&&behavior==='rejectSecond')return route.fulfill({status:409,json:{error:'fixture-conflict'}});
    if(attempts.length===2&&behavior==='unknownNoCommit')return route.fulfill({status:503,json:{error:'fixture-unknown'}});
    let result;
    if(path.endsWith('/alarms/draft')){
     assert.notEqual(body.rule.pointId,'source-point');assert.equal(body.rule.booleanValue,false);
     result=await f.clients.alarms.save(body.rule,body.enabled,body.expectedRuleRowVersion,body.expectedRevisionRowVersion);
     result={...envelope(),record:result.record};
    }else{
     const original=f.allPoints().find(p=>p.id===body.pointId);assert.deepEqual(body.iec104Inputs,original.inputs);assert.equal(body.name,original.name);
     const saved=await f.clients.points.save('draft',body.expectedRevisionRowVersion,{id:body.pointId,name:body.name,type:body.type,unit:body.unit,rowVersion:body.expectedPointRowVersion,inputs:body.iec104Inputs,historyPolicy:body.historyPolicy},true);result=pointWire(saved);
    }
    if(attempts.length===2&&behavior==='unknownCommitted')return route.fulfill({status:503,json:{error:'fixture-unknown'}});
    return route.fulfill({json:result});
   }
   throw Error(`Unexpected API ${req.method()} ${path}`);
  });
  const panel=page.getByRole('region',{name:'模板角色策略',exact:true}),batch=page.getByRole('region',{name:'模板角色策略批量分发',exact:true});
  const reset=async()=>{f=templatePolicyDistributionFixture();state=f.state;attempts=[];behavior='ok';await page.goto(process.argv[2]);await panel.waitFor();};
  const enter=async(mode='alarm')=>{
   await page.getByRole('button',{name:'已配置水浸设备',exact:false}).click();await panel.getByRole('combobox',{name:'策略角色',exact:true}).selectOption('alarm');await panel.getByRole('button',{name:'读取角色策略',exact:true}).click();await panel.getByRole('button',{name:'批量分发当前角色策略',exact:true}).click();await batch.waitFor();
   await batch.getByRole('combobox',{name:'分发策略类型'}).selectOption(mode);if(mode==='alarm')await batch.getByRole('combobox',{name:'分发来源告警'}).selectOption('source-alarm');
   for(let i=1;i<=3;i++)await batch.getByRole('checkbox',{name:'分发到 目标'+i,exact:true}).check();
  };
  const preview=async()=>{await batch.getByRole('button',{name:'读取整批并预览差异',exact:true}).click();await batch.getByRole('region',{name:'整批策略固定预览',exact:true}).waitFor();};
  const confirm=batch.getByRole('checkbox',{name:'已核对整批差异，并知晓逐项提交、首错停止及已成功项保留'}),save=batch.getByRole('button',{name:'确认逐项保存本批草稿',exact:true}),finish=batch.getByRole('button',{name:'结束本轮并刷新草稿',exact:true});
  const results=batch.getByRole('region',{name:'分发逐项结果',exact:true});
  const waitStopped=async()=>{await batch.getByText('本轮已停止；已保存项保留，后续项不会自动续跑。',{exact:true}).waitFor();};
  await reset();await enter();await preview();assert.equal(attempts.length,0);assert.equal(await save.isDisabled(),true);await batch.getByRole('region',{name:'整批策略固定预览',exact:true}).screenshot({path:'/tmp/template-policy-distribution-preview.png'});
  await confirm.check();await save.click();await batch.getByText('本轮已完成逐项处理。',{exact:true}).waitFor();assert.equal(await results.getByRole('cell',{name:'已保存',exact:true}).count(),3);assert.deepEqual(attempts.map(b=>b.expectedRevisionRowVersion),['5','6','7']);assert.equal(state.rules[0].rule.ruleId,'source-alarm');assert.equal(state.rules[0].rowVersion,'4');assert.equal(state.directory.equipment[0].attributeValues[0].value,'9007199254740993');await finish.click();await page.getByText('修订版本 8',{exact:false}).waitFor();
  // Definitive second rejection preserves first commit and leaves third unsubmitted.
  await reset();await enter();await preview();behavior='rejectSecond';await confirm.check();await save.click();await waitStopped();assert.equal(attempts.length,2);assert.equal(state.writes.length,1);assert.equal(await results.getByRole('cell',{name:'已保存',exact:true}).count(),1);assert.equal(await results.getByRole('cell',{name:'已拒绝',exact:true}).count(),1);assert.equal(await results.getByRole('cell',{name:'未提交',exact:true}).count(),1);await results.screenshot({path:'/tmp/template-policy-distribution-partial.png'});await finish.click();await page.getByText('修订版本 6',{exact:false}).waitFor();
  // An unknown second commit is reconciled in-place; old batch never resumes.
  await reset();await enter();await preview();behavior='unknownCommitted';await confirm.check();await save.click();await waitStopped();assert.equal(await finish.isDisabled(),true);assert.equal(attempts.length,2);assert.equal(state.writes.length,2);await batch.getByRole('button',{name:'核验本条未知结果',exact:true}).click();await batch.getByText('原目标已确认；未提交项仍不继续，请结束后重新建立清单。',{exact:true}).waitFor();assert.equal(attempts.length,2);assert.equal(await results.getByRole('cell',{name:'已保存',exact:true}).count(),2);assert.equal(await results.getByRole('cell',{name:'未提交',exact:true}).count(),1);await finish.click();await page.getByText('修订版本 7',{exact:false}).waitFor();
  // Uncommitted unknown remains guarded, then accepts only an advanced current draft.
  await reset();await enter();await preview();behavior='unknownNoCommit';await confirm.check();await save.click();await waitStopped();await batch.getByRole('button',{name:'核验本条未知结果',exact:true}).click();await batch.getByText('原请求结果仍未确认，请继续核验；不会自动重发。',{exact:true}).waitFor();assert.equal(await finish.isDisabled(),true);state.version='7';await batch.getByRole('button',{name:'核验本条未知结果',exact:true}).click();await batch.getByRole('button',{name:'接受当前目标草稿',exact:true}).click();assert.equal(await results.getByRole('cell',{name:'已核对现状',exact:true}).count(),1);assert.equal(attempts.length,2);await finish.click();await page.getByText('修订版本 7',{exact:false}).waitFor();
  // History defaults preserve; only one explicitly selected replacement is written.
  await reset();state.point.historyPolicy={...f.sourcePoint.historyPolicy,periodicMillis:2000};f.extra[0].historyPolicy={...f.sourcePoint.historyPolicy,periodicMillis:3000};f.extra[1].historyPolicy=structuredClone(f.sourcePoint.historyPolicy);await enter('history');await batch.getByRole('checkbox',{name:'允许替换 目标2 的历史策略',exact:true}).check();await preview();await page.setViewportSize({width:720,height:1300});await batch.getByRole('region',{name:'整批策略固定预览',exact:true}).screenshot({path:'/tmp/template-policy-distribution-mobile.png'});await confirm.check();await save.click();await batch.getByText('本轮已完成逐项处理。',{exact:true}).waitFor();assert.equal(attempts.length,1);assert.equal(state.point.historyPolicy.periodicMillis,2000);assert.equal(f.extra[0].historyPolicy.periodicMillis,1000);assert.equal(await results.getByRole('cell',{name:'保持 / 跳过',exact:true}).count(),2);await finish.click();await page.getByText('修订版本 6',{exact:false}).waitFor();
  // Refresh recovers only the current unknown target, never the old batch.
  await reset();await enter();await preview();behavior='unknownCommitted';await confirm.check();await save.click();await waitStopped();await page.evaluate(()=>window.policyFixture.remount());await panel.getByRole('button',{name:'核对策略保存结果',exact:true}).click();await page.waitForFunction(()=>!Object.keys(sessionStorage).some(k=>k.startsWith('powercomm.template-policy.pending:')));assert.equal(attempts.length,2);assert.equal(state.writes.length,2);assert.equal(state.rules.some(r=>r.rule.pointId==='target-point-3'),false);assert.equal(await batch.count(),0);
  assert.deepEqual(errors,[]);console.log('PASS: production batch preview / no writes before confirmation / own CAS revisions / partial rejection stops / unknown read-back without resume / explicit acceptance / history preservation and replacement / refresh target-only recovery / stable identities; controlled API only');
 }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exit(1);});
