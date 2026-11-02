// Real Chrome with production equipment components and intercepted API responses.
const {chromium}=require('playwright'),assert=require('node:assert/strict');
(async()=>{
 const {templatePolicyReuseFixture}=await import('../fixtures/template-policy-reuse.mjs'),f=templatePolicyReuseFixture(),state=f.state;
 let denySource=false,unknownCommit=false;const writes=[],errors=[];
 const browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
 try{
  const page=await browser.newPage({viewport:{width:1440,height:1250}});page.on('pageerror',e=>errors.push(e.message));
  const envelope=()=>({schemaVersion:1,projectId:f.context.projectId,revisionId:'draft',revisionRowVersion:state.version});
  const pointWire=p=>({schemaVersion:'1',projectId:f.context.projectId,revisionId:'draft',pointId:p.id,name:p.name,type:p.type,unit:p.unit,rowVersion:p.rowVersion,iec104Inputs:p.inputs,historyPolicy:p.historyPolicy});
  await page.route('**/api/**',async route=>{
   const req=route.request(),path=new URL(req.url()).pathname;
   if(req.method()==='GET'){
    if(path==='/api/v1/equipment/draft')return route.fulfill({json:{...envelope(),rowVersion:'2',directory:state.directory}});
    if(path==='/api/v1/alarms/draft')return route.fulfill({json:{...envelope(),rules:state.rules}});
    if(path==='/api/v1/draft-points/list'){
     if(denySource)return route.fulfill({status:403,json:{error:'forbidden'}});
     return route.fulfill({json:{...envelope(),schemaVersion:'1',points:[state.point,f.sourcePoint].map(pointWire),nextAfterPointId:null}});
    }
    if(path==='/api/v1/draft-channels/list')return route.fulfill({json:{...envelope(),schemaVersion:'1',channels:[{channelId:state.channel.id,nodeId:state.channel.nodeId,protocolId:'iec104',role:'acquisition',enabled:true,rowVersion:'1',iec104Client:state.channel.settings}],nextAfterChannelId:null}});
   }
   if(req.method()==='PUT'&&['/api/v1/alarms/draft','/api/v1/draft-points'].includes(path)){
    const body=req.postDataJSON();writes.push({path,body});assert.equal(body.expectedRevisionRowVersion,state.version);assert.equal(req.headers()['x-csrf-token'],'fixture');
    let result;
    if(path.endsWith('/alarms/draft')){
     assert.equal(body.rule.pointId,'alarm-point');assert.equal(body.rule.bindingId,'source-binding');assert.equal(body.rule.booleanValue,false);
     const record={rule:body.rule,enabled:body.enabled,rowVersion:String(BigInt(body.expectedRuleRowVersion)+1n)};state.rules=state.rules.filter(r=>r.rule.ruleId!==body.rule.ruleId).concat(record);result={...envelope(),record};
    }else{
     assert.equal(body.pointId,'alarm-point');assert.equal(body.name,state.point.name);assert.deepEqual(body.iec104Inputs,state.point.inputs);
     state.point={...state.point,historyPolicy:body.historyPolicy,rowVersion:String(BigInt(body.expectedPointRowVersion)+1n)};result=pointWire(state.point);
    }
    state.version=String(BigInt(state.version)+1n);result.revisionRowVersion=state.version;
    return unknownCommit?route.fulfill({status:503,json:{error:'fixture-unknown'}}):route.fulfill({json:result});
   }
   throw Error(`Unexpected API ${req.method()} ${path}`);
  });
  await page.goto(process.argv[2]);const panel=page.getByRole('region',{name:'模板角色策略',exact:true});await panel.waitFor();
  const read=async()=>{await panel.getByRole('combobox',{name:'策略角色',exact:true}).selectOption('alarm');await panel.getByRole('button',{name:'读取角色策略',exact:true}).click();await panel.getByRole('combobox',{name:'策略复用来源设备',exact:true}).waitFor();};
  const source=async()=>{await panel.getByRole('combobox',{name:'策略复用来源设备'}).selectOption('source-device');await panel.getByRole('button',{name:'读取复用来源策略',exact:true}).click();await panel.getByRole('combobox',{name:'策略复用来源告警'}).waitFor();};
  const preview=async()=>{await panel.getByRole('combobox',{name:'策略复用来源告警'}).selectOption('source-alarm');await panel.getByRole('button',{name:'预览复用这条告警',exact:true}).click();await panel.getByRole('region',{name:'策略固定预览',exact:true}).waitFor();};
  const confirm=panel.getByRole('checkbox',{name:'已核对来源、角色极性、参数及本次仅保存一条策略'}),save=panel.getByRole('button',{name:'确认保存本条策略草稿',exact:true});
  // Source read denial clears cached target/source context and makes no write.
  await read();denySource=true;await panel.getByRole('combobox',{name:'策略复用来源设备'}).selectOption('source-device');await panel.getByRole('button',{name:'读取复用来源策略',exact:true}).click();
  await panel.waitFor({state:'detached'});assert.equal(writes.length,0);denySource=false;await page.reload();await read();await source();
  await page.waitForFunction(el=>el.disabled,await page.getByRole('textbox',{name:'名称',exact:true}).first().elementHandle());
  await preview();await panel.getByText('有效原值：来源 true → 目标 false。已按目标角色极性转换，请逐项确认。',{exact:true}).waitFor();assert.equal(await save.isDisabled(),true);assert.equal(writes.length,0);
  await panel.getByRole('region',{name:'策略固定预览',exact:true}).screenshot({path:'/tmp/template-policy-reuse-preview.png'});
  // A source edit after preview invalidates the sealed proof before any write.
  state.rules[0].rule.guidance='已更新的处置流程';await confirm.check();await save.click();await panel.getByText('复用预览已失效，请重新读取来源与目标。',{exact:true}).waitFor();assert.equal(writes.length,0);
  await panel.getByRole('button',{name:'取消策略复用',exact:true}).click();await source();await preview();await confirm.check();await save.click();await page.getByText('修订版本 6',{exact:false}).waitFor();assert.equal(writes.length,1);
  const targetId=writes[0].body.rule.ruleId,sourceBefore=structuredClone(state.rules.find(r=>r.rule.ruleId==='source-alarm'));
  assert.equal(writes[0].body.expectedRuleRowVersion,'0');assert.notEqual(targetId,'source-alarm');assert.deepEqual(state.rules.find(r=>r.rule.ruleId==='source-alarm'),sourceBefore);
  // Re-copying the identical strategy is not another create.
  await read();await source();await panel.getByRole('combobox',{name:'策略复用来源告警'}).selectOption('source-alarm');await panel.getByRole('button',{name:'预览复用这条告警',exact:true}).click();await panel.getByText('目标已存在相同策略，请核对原规则，不重复创建。',{exact:true}).waitFor();assert.equal(writes.length,1);
  await panel.getByRole('button',{name:'取消策略复用',exact:true}).click();state.rules.find(r=>r.rule.ruleId==='source-alarm').rule.severity='critical';state.rules.find(r=>r.rule.ruleId==='source-alarm').rowVersion='5';state.version='7';
  await page.getByRole('button',{name:'刷新目录',exact:true}).click();await page.getByText('修订版本 7',{exact:false}).waitFor();await read();await source();await panel.getByRole('combobox',{name:'策略复用目标告警'}).selectOption(targetId);await preview();await confirm.check();await save.click();await page.getByText('修订版本 8',{exact:false}).waitFor();
  assert.equal(writes.length,2);assert.equal(writes[1].body.rule.ruleId,targetId);assert.equal(writes[1].body.rule.ruleVersion,writes[0].body.rule.ruleVersion);assert.equal(writes[1].body.expectedRuleRowVersion,'1');assert.equal(writes[1].body.rule.severity,'critical');
  // Copy history independently; after a lost response, verify target without source.
  await read();await source();await panel.getByRole('button',{name:'预览复用历史策略',exact:true}).click();await page.setViewportSize({width:720,height:1250});await panel.getByRole('region',{name:'策略固定预览',exact:true}).screenshot({path:'/tmp/template-policy-reuse-mobile.png'});unknownCommit=true;await confirm.check();await save.click();await panel.getByRole('button',{name:'核对策略保存结果',exact:true}).waitFor();assert.equal(writes.length,3);
  assert.deepEqual(state.point.historyPolicy,f.sourcePoint.historyPolicy);assert.equal(f.sourcePoint.rowVersion,'3');assert.equal(state.directory.equipment[0].attributeValues[0].value,'9007199254740993');
  state.directory.equipment=state.directory.equipment.filter(e=>e.equipmentId!=='source-device');state.version='10';await page.evaluate(()=>window.policyFixture.remount());await panel.getByRole('button',{name:'核对策略保存结果',exact:true}).click();await page.getByText('修订版本 10',{exact:false}).waitFor();
  await page.waitForFunction(()=>!Object.keys(sessionStorage).some(k=>k.startsWith('powercomm.template-policy.pending:')));assert.equal(writes.length,3);assert.equal(await page.evaluate(()=>Object.keys(sessionStorage).some(k=>k.startsWith('powercomm.template-policy.pending:'))),false);assert.deepEqual(errors,[]);
  console.log('PASS: production role-policy reuse / source denial clears data / source edit invalidates preview / explicit true-to-false polarity / new target ID / duplicate refusal / explicit existing-rule replacement / history-only copy / unknown target reconciliation without source or replay / stable IDs and integer attributes; controlled API only');
 }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exit(1);});
