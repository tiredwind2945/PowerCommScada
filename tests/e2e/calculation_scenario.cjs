"use strict";
// Two real independent Forward processes and IEC104 simulators. All business
// edits use the shipped engineering controls; assertions query their real APIs.
const assert=require("node:assert/strict"),fs=require("node:fs"),path=require("node:path");
const projectId="default-project",revisionId="loop-revision",batchId="loop-calculation-batch";
const evidence={schemaVersion:1,controlledApi:false};
const artifactDir=()=>process.env.POWERCOMMSCADA_CALCULATION_ARTIFACT_DIR||"/tmp/powercommscada-calculation-browser";
function saveEvidence(){fs.mkdirSync(artifactDir(),{recursive:true});fs.writeFileSync(path.join(artifactDir(),"result.json"),JSON.stringify(evidence,null,2)+"\n");}
async function readSameBatch({until,restore,query,operationId}){
 return until(async()=>{
  await restore();const body=await query();
  if(body.code==='SCOPE_CHANGED')return null;
  assert.equal(body.code,undefined,'only a scope-change response may retry the same read');
  assert.equal(body.projectId,projectId);assert.equal(body.batchId,batchId);assert.equal(body.revisionId,revisionId);
  if(operationId!==undefined)assert.equal(body.queriedOperationId,operationId,'read only the retained original operation');
  return body;
 },Boolean,'current authorized receipt for the same original batch/operation',20000);
}
async function readOriginalOperation({page,clickApi,until,showPublication}){
 const original=await page.locator('#publication-batch-operation').textContent();assert.ok(original?.trim(),'original operation must remain visible');
 return readSameBatch({until,restore:showPublication,operationId:original,query:async()=>{
  assert.equal(await page.locator('#publication-batch-operation').textContent(),original,'security revalidation must preserve the original operation ID');
  return clickApi('#publication-batch-operation-check','/api/v1/publication-batches/operations','GET',[200,403]);
 }});
}
async function readOriginalBatch({page,clickApi,until,showPublication}){
 return readSameBatch({until,restore:showPublication,query:async()=>{
  for(const [selector,original] of [['#publication-batch-id',batchId],['#publication-batch-revision',revisionId]]){
   const input=page.locator(selector),actual=await input.inputValue();
   if(actual===original)continue;
   assert.equal(actual,'','never replace a different original batch reference');
   if(!await input.isEnabled()){
    // A restored dispatch intent retains batchId, but has no revisionId.
    // The GET needs only that original batch; validate its revision below.
    if(selector==='#publication-batch-revision')continue;
    return {code:'SCOPE_CHANGED'};
   }
   await input.fill(original);
  }
  return clickApi('#publication-batch-check','/api/v1/publication-batches','GET',[200,403]);
 }});
}
const ref=pointId=>({op:"ref",pointId}),constant=value=>({op:"constant",valueType:"float64",value});
async function editExpression(group,node){
 await group.locator(":scope > label select").first().selectOption(node.op);
 if(node.op==="ref")await group.locator(":scope > label select").nth(1).selectOption(node.pointId);
 else if(node.op==="constant"){
  await group.locator(":scope > label select").nth(1).selectOption(node.valueType);
  await group.locator(":scope > label input").fill(String(node.value));
 }else for(let index=0;index<node.args.length;++index)await editExpression(group.locator(":scope > fieldset").nth(index),node.args[index]);
}
async function createDraft({page,context,origin,clickApi,until,info,control}){
 fs.mkdirSync(artifactDir(),{recursive:true});
 await page.locator("#engineering-nav-acquisition").click();
 const selectDevice=async id=>page.locator('[aria-label="采集设备列表"]').getByRole("button").filter({has:page.getByText(id,{exact:true})}).click();
 const physical=async(index,channel)=>{
  await page.locator("#draft-point-check").click();await page.locator("#draft-point-new").click();
  await page.locator("#draft-point-id").fill(`temperature-${index}`);await page.locator("#draft-point-name").fill(`节点${index}温度`);
  await page.locator("#draft-point-type").selectOption("analog");await page.locator("#draft-point-unit").fill("℃");
  await page.locator("#draft-point-binding").fill(`temperature-binding-${index}`);assert.equal(await page.locator("#draft-point-channel").inputValue(),channel);
  await page.locator("#draft-point-ioa").fill("2001");await page.locator("#draft-point-type-id").selectOption("13");await page.locator("#draft-point-enabled").check();
  await page.locator("#draft-point-history").check();await page.locator("#draft-point-history-source").selectOption("realtime");
  await clickApi("#draft-point-create","/api/v1/draft-points","POST",[201]);
 };
 await selectDevice("loop-channel");await physical(1,"loop-channel");
 await page.locator("#draft-channel-new").click();
 for(const [key,value] of Object.entries({id:"loop-channel-2",node:"loop-node-2",remoteAddress:"127.0.0.1",port:String(info.secondaryDevicePort)}))await page.locator(`#draft-channel-${key}`).fill(value);
 await page.locator("#draft-channel-enabled").check();await clickApi("#draft-channel-create","/api/v1/draft-channels","POST",[201]);
 await physical(2,"loop-channel-2");
 await page.getByRole("button",{name:"工程总点表",exact:true}).click();
 const outputs=[{id:"temperature-average",name:"两节点平均温度",type:"analog",unit:"℃",expression:{op:"divide",args:[{op:"add",args:[ref("temperature-1"),ref("temperature-2")]},constant(2)]}},
  {id:"temperature-maximum",name:"两节点最高温度",type:"analog",unit:"℃",expression:{op:"max",args:[ref("temperature-1"),ref("temperature-2")]}},
  {id:"temperature-abnormal",name:"一号温度高于二号",type:"single_point",unit:"",expression:{op:"greater",args:[ref("temperature-1"),ref("temperature-2")]}}];
 for(const output of outputs){
  await page.locator("#draft-point-check").click();await page.locator("#draft-point-new-unbound").click();
  for(const [key,value] of Object.entries({id:output.id,name:output.name,unit:output.unit}))await page.locator(`#unbound-point-${key}`).fill(value);
  await page.locator("#unbound-point-type").selectOption(output.type);
  await clickApi('button:text-is("保存未绑定点草稿")',"/api/v1/draft-points","POST",[201]);
  // History is a separate explicit edit; the creation action creates identity.
  await page.locator("#draft-point-check").click();await page.getByRole("button",{name:output.name,exact:true}).click();
  await page.locator("#draft-point-history").check();await page.locator("#draft-point-history-source").selectOption("realtime");
  await clickApi("#draft-point-create","/api/v1/draft-points","PUT");
 }
 const panel=page.getByRole("region",{name:"中心计算点",exact:true});
 await panel.getByRole("button",{name:"读取计算草稿",exact:true}).click();
 await panel.getByRole("button",{name:"读取点位候选",exact:true}).click();
 for(const output of outputs){
  await panel.getByRole("button",{name:output.name,exact:true}).click();
  const definition=panel.getByRole("group",{name:`结果点 ${output.id}`,exact:true});
  await definition.getByLabel("输入允许偏差（毫秒）",{exact:true}).fill("30000");
  for(const id of ["temperature-1","temperature-2"]){
   await definition.locator(':scope > label').filter({hasText:/^添加输入/}).locator('select').selectOption(id);
   await definition.getByRole("group",{name:new RegExp(`^${id} ·`)}).getByLabel("最大有效年龄（毫秒）",{exact:true}).fill("60000");
  }
  await editExpression(definition.getByRole("group",{name:"表达式第 1 层",exact:true}),output.expression);
 }
 evidence.calculationReceipt=await clickApi('section[aria-label="中心计算点"] button:text-is("保存计算草稿")',"/api/v1/calculations/draft","PUT");
 const draft=await context.request.get(`${origin}/api/v1/calculations/draft?projectId=${projectId}&revisionId=${revisionId}`);assert.equal(draft.status(),200);evidence.calculationDraft=await draft.json();assert.equal(evidence.calculationDraft.configuration.definitions.length,3);
 await page.locator("#engineering-nav-alarms").click();
 const picker=page.locator('details[aria-label="从计算点创建普通告警"]');await picker.locator("summary").click();
 await picker.getByRole("button",{name:"读取当前计算定义",exact:true}).click();await picker.getByRole("button",{name:"从计算点 temperature-abnormal 新建告警",exact:true}).click();
 const form=page.locator("form.pc-alarm-editor");await form.getByLabel("规则 ID",{exact:true}).fill("temperature-abnormal-alarm");
 await form.locator('.pc-alarm-fields > label').filter({hasText:/^条件/}).locator('select').selectOption("booleanEquals");await form.locator('.pc-alarm-fields > label').filter({hasText:/^告警状态/}).locator('select').selectOption("true");
 await form.getByLabel("启用规则",{exact:true}).check();await form.getByRole("checkbox",{name:/我已核对来源/}).check();
 await clickApi('form.pc-alarm-editor button:text-is("保存草稿")',"/api/v1/alarms/draft","PUT");
 await page.locator("#engineering-nav-forwarding").click();
 const forwarding=page.locator("#forwarding-management-root");await forwarding.getByRole("button",{name:"读取实际采集点表",exact:true}).click();
 await until(()=>forwarding.getByRole("status").textContent(),text=>text.includes("已读取冻结草稿来源"),"calculated sources metadata loaded");
 // The original physical mapping remains in this real destination.
 await forwarding.getByRole("button",{name:"2. 源点与输出地址",exact:true}).click();
 for(const output of outputs){
  await forwarding.getByLabel("按点名或逻辑点 ID 查询",{exact:true}).fill(output.id);
  await clickApi('#forwarding-management-root button:text-is("查询源点")',"/api/v1/forwarding/sources","GET");
  const source=forwarding.locator(".pc-forwarding-point").filter({hasText:output.id});await source.getByRole("button").click();
  const keys=forwarding.getByLabel("UDP 输出键",{exact:true});await keys.last().fill(`center.derived.${output.id}`);
 }
 await forwarding.getByRole("button",{name:"3. 发送策略",exact:true}).click();
 await forwarding.getByLabel("发送方式",{exact:true}).selectOption("changeOrPeriodic");await forwarding.getByLabel("周期 ms",{exact:true}).fill("200");
 await forwarding.getByRole("button",{name:"4. 检查与保存",exact:true}).click();
 evidence.forwardingReceipt=await clickApi('#forwarding-management-root button:text-is("保存转发草稿") >> nth=0',"/api/v1/forwarding/draft","PUT");
 await page.locator("#engineering-nav-equipment").click();const equipment=page.locator("#equipment-management-root");
 await equipment.getByLabel("站点区域设备目录",{exact:true}).getByRole("button").filter({hasText:"E1浏览器设备"}).click();
 await until(()=>equipment.getByRole("button",{name:"添加点位槽",exact:true}).isEnabled(),value=>value,"current equipment directory loaded for result binding");
 await equipment.getByRole("button",{name:"添加点位槽",exact:true}).click();const slot=equipment.locator(".pc-equipment-card").last();
 await slot.getByLabel("槽名称",{exact:true}).fill("两节点平均温度");await slot.getByLabel("单位",{exact:true}).fill("℃");
 await slot.getByRole("group",{name:"允许点类型",exact:true}).getByRole("checkbox",{name:"单点状态",exact:true}).uncheck();
 await slot.getByRole("group",{name:"允许点类型",exact:true}).getByRole("checkbox",{name:"模拟量",exact:true}).check();
 await clickApi('#equipment-management-root button:text-is("读取草稿点表")',"/api/v1/draft-points/list","GET");await slot.getByLabel("绑定逻辑点",{exact:true}).selectOption("temperature-average");
 evidence.equipmentReceipt=await clickApi('#equipment-management-root button:text-is("保存设备草稿")',"/api/v1/equipment/draft","PUT");
 await page.screenshot({path:path.join(artifactDir(),"calculation-forwarding-draft.png")});
 const unpublished=await context.request.get(`${origin}/api/v1/calculations/point?projectId=${projectId}&pointId=temperature-average`);assert.notEqual(unpublished.status(),200,"draft never creates a current calculated value");
 // The real devices must expose every declared input before publication can
 // establish its complete snapshot. Waiting for Ready before seeding new
 // simulator IOAs would leave both collectors correctly waiting for first data.
 await control('update',{ioa:1001,value:true});
 await control('update',{ioa:2001,value:20});
 await control('update',{device:2,ioa:2001,value:30});
 evidence.initialPhysicalValuesSeededBeforePublication=true;
 evidence.draftComplete=true;saveEvidence();
 console.log("PASS: formal UI two-node physical temperature inputs → three unbound logical results → typed average/max/Boolean definitions → history + calculated ordinary alarm → explicit derived mappings without acquisition channels");
}
async function publish({page,context,origin,clickApi,until,showPublication}){
 await page.locator("#publication-create-id").fill("loop-publication");await page.locator("#publication-create-revision").fill(revisionId);
 for(const node of ["loop-node","loop-node-2"]){
  await page.locator("#publication-create-node").fill(node);await clickApi("#draft-prepare-check","/api/v1/draft-artifacts","GET");await clickApi("#draft-prepare-save","/api/v1/draft-artifacts","POST",[200,201]);
 }
 await page.locator("#publication-batch-id").fill(batchId);await page.locator("#publication-batch-revision").fill(revisionId);
 const sources=await clickApi("#publication-batch-load","/api/v1/publication-batches/sources","GET");assert.deepEqual(sources.nodes.map(node=>node.nodeId).sort(),["loop-node","loop-node-2"]);evidence.batchSources=sources;
 evidence.batchCreated=await clickApi("#publication-batch-create","/api/v1/publication-batches","POST",[200,201]);
 evidence.batchDispatched=await clickApi("#publication-batch-dispatch","/api/v1/publication-batches/dispatch","POST",[200,202]);
 if(evidence.batchDispatched.code==='SCOPE_RESULT_UNKNOWN'){
  await showPublication();
  evidence.dispatchOriginalReceipt=await readOriginalOperation({page,clickApi,until,showPublication});
 }
 evidence.batchReady=await until(async()=>{const response=await context.request.get(`${origin}/api/v1/publication-batches?projectId=${projectId}&batchId=${batchId}`);const body=await response.json();if(response.status()===403&&body.code==="SCOPE_CHANGED")return null;assert.equal(response.status(),200,JSON.stringify(body));return body;},body=>body?.runtimeReady===true,"all nodes durably Applied and common trusted runtime Ready",60000);
 const confirmed=await readOriginalBatch({page,clickApi,until,showPublication});assert.equal(confirmed.runtimeReady,true);
 saveEvidence();console.log("PASS: immutable two-node aggregate publication → every actual Applied proof → one committed active revision → common trusted runtime readiness");
}
async function verifyPublished({page,context,origin,clickApi,until,control,status,showPublication,enterRestoredWorkspace}){
 const latest=async id=>{const response=await context.request.get(`${origin}/api/v1/calculations/point?projectId=${projectId}&pointId=${id}`);return {status:response.status(),...await response.json()};};
 const expected=async(avg,max,abnormal)=>{
  const wanted={"temperature-average":avg,"temperature-maximum":max,"temperature-abnormal":abnormal};
  const result={};for(const[id,value]of Object.entries(wanted))result[id]=await until(()=>latest(id),body=>body.status===200&&body.availability==="current"&&body.value?.value===value,`current ${id}=${value}`,20000);return result;
 };
 await until(status,body=>body.clients===1&&body.secondaryClients===1,"exactly one collector per independent source",20000);
 await control("update",{ioa:2001,value:20});await control("update",{device:2,ioa:2001,value:30});evidence.initial=await expected(25,30,false);saveEvidence();
 await control("update",{ioa:2001,value:40});evidence.updated=await expected(35,40,true);saveEvidence();
 evidence.alarm=await until(async()=>{const response=await context.request.get(`${origin}/api/v1/alarms/states?projectId=${projectId}&ruleId=temperature-abnormal-alarm`);return response.status()===200?response.json():null;},body=>body?.states[0]?.state.active&&body.states[0].state.synchronized,"calculated ordinary alarm active",20000);
 evidence.output=await until(status,body=>body.forwardingSamples.some(sample=>sample.key==="center.derived.temperature-average"&&sample.value===35&&sample.validity===0)&&body.forwardingSamples.some(sample=>sample.key==="center.derived.temperature-abnormal"&&sample.value===true&&sample.validity===0),"actual native Forward UDP carries center-derived typed output",20000);
 saveEvidence();console.log("PASS: current two-node average/max/Boolean, calculated ordinary alarm and actual native Forward UDP update together");
 const now=Math.floor(Date.now()/1000),query=new URLSearchParams({projectId,pointId:"temperature-average",fromSeconds:String(now-300),fromNanos:"0",throughSeconds:String(now+1),throughNanos:"0",limit:"100"});
 evidence.history=await until(async()=>{const response=await context.request.get(`${origin}/api/v1/history/points?${query}`);return response.status()===200?response.json():null;},body=>body?.samples?.some(sample=>sample.sourceKind==='calculated'&&sample.value?.value===35),"calculated sample stored with independent execution/input evidence",15000);
 saveEvidence();
 const exported=await context.request.get(`${origin}/api/v1/history/points-export?${new URLSearchParams({...Object.fromEntries(query),limit:"500"})}`);evidence.export=await exported.json();saveEvidence();assert.equal(exported.status(),200,`calculated history snapshot export: ${JSON.stringify(evidence.export)}`);assert.equal(evidence.export.complete,true);
 await enterRestoredWorkspace('/ops');await page.locator("#ops-tab-equipment").click();
 const equipment=page.locator("#equipment-runtime-root"),equipmentProject=equipment.getByLabel("选择设备工程",{exact:true});
 await until(()=>equipmentProject.locator(`option[value="${projectId}"]`).count(),Boolean,"published equipment project appears in the authorized directory");
 await until(async()=>{
  const revalidate=page.getByRole('button',{name:'重新核验并读取',exact:true});
  if(await revalidate.isVisible()&&await revalidate.isEnabled()){await revalidate.click();return false;}
  if(!await equipmentProject.isVisible()||!await equipmentProject.isEnabled())return false;
  if(await equipmentProject.inputValue()!==projectId){await equipmentProject.selectOption(projectId);return false;}
  return await equipment.getByRole('button').filter({hasText:'E1浏览器设备'}).count()===1;
 },Boolean,'authorized published device after workspace restoration and project selection',20000);
 await equipment.getByRole("button").filter({hasText:"E1浏览器设备"}).click();
 await until(()=>equipment.locator(".pc-equipment-details").textContent(),text=>text.includes("temperature-average")&&text.includes("35"),"published device slot consumes calculated stream",15000);
 await page.screenshot({path:path.join(artifactDir(),"published-calculation-runtime.png")});
 await control("forward2-stop");evidence.sourceLost=await until(()=>latest("temperature-average"),body=>body.status===200&&body.availability!=="current"&&body.value===null||body.status===403&&["CALCULATION_ACCESS_DENIED","SCOPE_CHANGED"].includes(body.code),"source session loss closes trusted access or exposes an invalid calculated result",10000);
 await control('forward2-start');await until(status,body=>body.clients===1&&body.secondaryClients===1,'both independent sources reconnect',20000);
 await enterRestoredWorkspace('/engineering');
 const detailed=page.getByRole('button',{name:'详细配置',exact:true});if(await detailed.isVisible()&&await detailed.isEnabled())await detailed.click();
 const projects=page.locator('#project-select');await until(async()=>await projects.isVisible()&&await projects.locator(`option[value="${projectId}"]`).count(),Boolean,'restore the original project for explicit batch reconciliation');
 if(await projects.inputValue()!==projectId)await projects.selectOption(projectId);await showPublication();
 await page.locator('#publication-batch-id').fill(batchId);await page.locator('#publication-batch-revision').fill(revisionId);
 await readOriginalBatch({page,clickApi,until,showPublication});
 evidence.reconcile=await clickApi('#publication-batch-reconcile','/api/v1/publication-batches/reconcile','POST',[202]);
 if(evidence.reconcile.code==='SCOPE_RESULT_UNKNOWN'){await showPublication();evidence.reconcileOriginal=await readOriginalOperation({page,clickApi,until,showPublication});}
 evidence.reconnectedBatch=await until(async()=>{const response=await context.request.get(`${origin}/api/v1/publication-batches?projectId=${projectId}&batchId=${batchId}`);return response.status()===200?response.json():null;},body=>body?.runtimeReady===true,'explicit same-batch reconciliation obtains current proofs without activation',40000);
 assert.deepEqual(evidence.reconnectedBatch.nodes.map(node=>[node.publicationId,node.taskStatus,node.taskRowVersion,node.appliedProof]),evidence.batchReady.nodes.map(node=>[node.publicationId,node.taskStatus,node.taskRowVersion,node.appliedProof]),'reconciliation preserves every completed original task and Applied proof');
 await control('update',{ioa:2001,value:40});await control('update',{device:2,ioa:2001,value:30});evidence.reconnectedCurrent=await expected(35,40,true);
 for(const id of Object.keys(evidence.reconnectedCurrent))assert.notEqual(evidence.reconnectedCurrent[id].executionId,evidence.updated[id].executionId,'reconciliation requires a new complete calculation execution');
 saveEvidence();
 const goodBeforeStop=(await status()).forwardingReceived;
 try {
  evidence.reconnectedOutput=await until(status,body=>body.forwardingSamples.some(sample=>sample.ordinal>goodBeforeStop&&sample.key==='center.derived.temperature-average'&&sample.value===35&&sample.validity===0),'derived output is actively good immediately before SCADA stops',10000);
 } catch(error) {
  evidence.outputFailure={health:await (await context.request.get(`${origin}/api/v1/health`,{timeout:5000})).json(),current:await latest('temperature-average')};
  saveEvidence();throw error;
 }
 saveEvidence();
 await control("scada-stop");const before=(await status()).forwardingReceived;await control("update",{value:false});
 evidence.rawDuringCenterStop=await until(status,body=>body.forwardingSamples.some(sample=>sample.ordinal>before&&sample.key==="center.forwarded.position"&&sample.value===false&&sample.validity===0),"physical forwarding continues while center is stopped",10000);
 // Check the post-lease stream, not the receiver's retained older rows.
 await new Promise(resolve=>setTimeout(resolve,1400));const cutoff=(await status()).forwardingReceived;
 await new Promise(resolve=>setTimeout(resolve,1400));const after=await status();
 assert.equal(after.forwardingSamples.some(sample=>sample.ordinal>cutoff&&sample.key.startsWith("center.derived.")&&sample.validity===0),false,"expired center lease never emits old good derived values");
 evidence.centerStopped=after;evidence.complete=true;saveEvidence();
 console.log("PASS: two-node average/max/Boolean → current results → ordinary alarm + exact history/export → actual native derived UDP; input disconnect closes calculated validity, SCADA stop preserves physical forwarding and expires old good derived output");
}
module.exports={createDraft,publish,verifyPublished,testHelpers:{readSameBatch,readOriginalOperation,readOriginalBatch}};
