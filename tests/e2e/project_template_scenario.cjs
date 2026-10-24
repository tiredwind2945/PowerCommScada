"use strict";
// Formal shipped browser, real SCADA/MySQL and independent Forward. The batch
// fault uses route.fetch() to commit a real request, then drops only its reply.
// No substituted success body, application state injection or business SQL writes.
const assert=require("node:assert/strict"),fs=require("node:fs"),path=require("node:path");
const projectId="default-project",revisionId="loop-revision";
const evidence={schemaVersion:1,controlledApi:false};
const artifactDir=()=>process.env.POWERCOMMSCADA_PROJECT_TEMPLATE_ARTIFACT_DIR||"/tmp/powercommscada-project-template-browser";
function saveEvidence(){fs.mkdirSync(artifactDir(),{recursive:true});fs.writeFileSync(path.join(artifactDir(),"result.json"),JSON.stringify(evidence,null,2)+"\n");}
async function readDraft(context,origin){const response=await context.request.get(`${origin}/api/v1/equipment/draft?projectId=${projectId}&revisionId=${revisionId}`);assert.equal(response.status(),200);return response.json();}
async function verifyTemplateBatchUnknown({page,context,origin,clickApi,until},version){
 const panel=page.locator("#equipment-management-root"),library=panel.getByLabel("工程设备模板库",{exact:true}),codes=["T3-BATCH-A","T3-BATCH-B","T3-BATCH-C"],names=["批次设备 A","批次设备 B","批次设备 C"];
 // Use a separate real template with optional fields for intentionally unbound
 // batch devices. The original E1 continues to require its genuine values and
 // position binding; this scenario must not weaken or change that instance.
 const sourceVersion=structuredClone(version),beforeTemplate=await readDraft(context,origin),originalDevice=beforeTemplate.directory.equipment.find(d=>d.code==="E1-QF");
 assert.equal(originalDevice.projectTemplate.versionId,sourceVersion.versionId);
 await library.getByRole("button",{name:"新建空模板",exact:true}).click();
 const optionalDefinition={...structuredClone(sourceVersion.definition),name:"批次可选模板",attributeDefinitions:sourceVersion.definition.attributeDefinitions.map(definition=>({...definition,required:false})),slots:sourceVersion.definition.slots.map(slot=>({...slot,required:false}))};
 await library.getByRole("textbox",{name:"工程模板定义JSON",exact:true}).fill(JSON.stringify(optionalDefinition));
 const optionalTemplateId=await library.getByRole("textbox",{name:"工程模板ID",exact:true}).inputValue();
 await library.getByRole("button",{name:"校验并加入不可变版本到本地草稿",exact:true}).click();
 await library.getByText("不可变版本已加入本地目录；保存设备草稿后持久化，运行实例不会自动升级。",{exact:true}).waitFor();
 const optionalTemplateReceipt=await clickApi('#equipment-management-root button:text-is("保存设备草稿")',"/api/v1/equipment/draft","PUT");
 await until(()=>panel.getByRole("status").first().textContent(),text=>text.includes("已保存"),"separate optional batch template persisted through the formal library editor");
 const withTemplate=await readDraft(context,origin);version=withTemplate.directory.projectTemplates.versions.find(v=>v.templateId===optionalTemplateId);
 assert.ok(version);assert.notEqual(version.templateId,sourceVersion.templateId);assert.equal(version.definition.name,"批次可选模板");
 assert.ok(version.definition.attributeDefinitions.every(definition=>!definition.required));assert.ok(version.definition.slots.every(slot=>!slot.required));
 assert.deepEqual(version.definition.roles,sourceVersion.definition.roles);assert.deepEqual(withTemplate.directory.equipment.find(d=>d.equipmentId===originalDevice.equipmentId),originalDevice,"creating the optional template leaves the original required E1 instance unchanged");
 assert.deepEqual(withTemplate.directory.projectTemplates.versions.find(v=>v.templateId===sourceVersion.templateId&&v.versionId===sourceVersion.versionId),sourceVersion,"the original fixed template is immutable");
 for(let index=0;index<codes.length;++index){
  await panel.getByLabel("站点区域设备目录",{exact:true}).getByRole("button",{name:"新建设备",exact:true}).click();
  const fields=panel.locator(".pc-equipment-details > .pc-equipment-fields");
  await fields.getByLabel("名称",{exact:true}).fill(names[index]);await fields.getByLabel("编码",{exact:true}).fill(codes[index]);
 }
 const createReceipt=await clickApi('#equipment-management-root button:text-is("保存设备草稿")',"/api/v1/equipment/draft","PUT");
 await until(()=>panel.getByRole("status").first().textContent(),text=>text.includes("已保存"),"three empty batch devices saved through the formal editor");
 const initial=await readDraft(context,origin),devices=codes.map(code=>initial.directory.equipment.find(d=>d.code===code));
 assert.ok(devices.every(Boolean));for(const device of devices){assert.equal(device.projectTemplate,undefined);assert.deepEqual(device.pointBindings,[]);assert.deepEqual(device.slots,[]);}
 await library.getByRole("combobox",{name:"工程模板固定版本",exact:true}).selectOption(`${version.templateId}/${version.versionId}`);
 const targets=library.getByRole("group",{name:"明确选择采用/升级目标（最多10台）",exact:true});
 for(const name of names)await targets.getByRole("checkbox",{name:`${name} · 手工/内置定义`,exact:true}).check();
 await library.getByRole("checkbox",{name:"同步采用已绑定角色的普通告警/历史建议（新告警默认停用，已有历史保持）",exact:true}).uncheck();
 await library.getByRole("button",{name:"预览选定设备采用/升级",exact:true}).click();
 const preview=library.getByRole("region",{name:"工程模板采用固定预览",exact:true});await preview.waitFor();
 assert.equal(await preview.locator("table").first().locator("tbody tr").count(),3);await preview.getByRole("checkbox").check();
 const writes=[],queries=[],routeErrors=[],pattern="**/api/v1/equipment/draft",onRequest=request=>{const url=new URL(request.url());if(request.method()==="GET"&&url.pathname==="/api/v1/equipment/operations")queries.push(url.searchParams.get("operationId"));};
 const dropSecond=async route=>{
  if(route.request().method()!=="PUT")return route.continue();
  const entry={request:route.request().postDataJSON(),status:null,receipt:null,dropped:false};writes.push(entry);
  try{
   assert.ok(writes.length<=2,"the third device and all already committed operations must remain unsubmitted");
   const response=await route.fetch();entry.status=response.status();entry.receipt=await response.json();
   assert.equal(response.status(),200,`real equipment SQL response: ${JSON.stringify(entry.receipt)}`);
   assert.equal(entry.receipt.operationId,entry.request.operationId);
   if(writes.length===2){entry.dropped=true;await route.abort("connectionfailed");}else await route.fulfill({response});
  }catch(error){routeErrors.push(error);await route.abort("failed").catch(()=>{});}
 };
 page.on("request",onRequest);await page.route(pattern,dropSecond);
 try{
  await preview.getByRole("button",{name:"逐设备提交采用与选定策略",exact:true}).click();
  const report=panel.getByRole("region",{name:"工程模板逐设备提交结果",exact:true});
  await until(()=>report.locator("tbody tr").allTextContents(),rows=>rows.length===3&&rows[0].includes("已保存")&&rows[1].includes("结果未知")&&rows[2].includes("未提交"),"first confirmed, second unknown and third never submitted");
  if(routeErrors.length)throw routeErrors[0];assert.equal(writes.length,2);assert.ok(writes[1].dropped);
  const reportRows=await report.locator("tbody tr").allTextContents(),unknownId=await report.locator("tbody tr").nth(1).locator("code").textContent();
  assert.equal(unknownId,writes[1].receipt.operationId);assert.equal(writes[0].request.operationId,writes[0].receipt.operationId);assert.notEqual(writes[0].request.operationId,unknownId);
  const persisted=await readDraft(context,origin);
  function assertStopped(body){for(let index=0;index<devices.length;++index){const device=body.directory.equipment.find(d=>d.equipmentId===devices[index].equipmentId);assert.ok(device);if(index<2){assert.equal(device.projectTemplate.versionId,version.versionId);assert.equal(device.projectTemplate.templateId,version.templateId);assert.deepEqual(device.pointBindings,[]);}else assert.deepEqual(device,devices[index],"third empty device is unchanged in real SQL");}}
  assertStopped(persisted);assert.equal(queries.length,0,"unknown receipt requires an explicit original-operation query");
  await page.screenshot({path:path.join(artifactDir(),"batch-second-reply-lost.png")});
  // Restored multi-workspace sessions select their authorized entry again.
  // No UI state, pending-operation storage or response body is injected.
  const acceptReloadDialog=dialog=>void dialog.accept();page.on("dialog",acceptReloadDialog);try{await page.reload();}finally{page.off("dialog",acceptReloadDialog);}await page.waitForURL(url=>url.pathname==="/workspaces");
  await page.locator('#workspace-list a[href="/engineering"]').click();await page.waitForURL(url=>url.pathname==="/engineering");
  // Before a project/draft is loaded the pending equipment component has not
  // mounted. Use the real detailed entry in that case. Once mounted, its
  // project selector may intentionally be locked by the original operation.
  const projects=page.locator("#project-select"),detailed=page.getByRole("button",{name:"详细配置",exact:true});
  await until(async()=>{if(await panel.locator(".pc-equipment-warning").isVisible())return true;if(await projects.isVisible()&&await projects.locator(`option[value="${projectId}"]`).count()&&(await projects.inputValue()===projectId||await projects.isEnabled()))return true;if(await detailed.isVisible()&&await detailed.isEnabled())await detailed.click();return false;},Boolean,"restored project/draft uses an available visible engineering entry");
  await projects.waitFor({state:"visible"});if(await projects.inputValue()!==projectId){assert.equal(await projects.isEnabled(),true);await projects.selectOption(projectId);}
  assert.equal(await projects.inputValue(),projectId,"the pending operation keeps its original visible project scope");
  await until(()=>page.locator("#engineering-draft-revision").textContent(),text=>text===revisionId,"restore the same saved draft without creating another revision");
  const restoredEquipmentAutomatically=await panel.locator(".pc-equipment-warning").isVisible();
  if(!restoredEquipmentAutomatically)await page.locator("#engineering-nav-equipment").click();
  await until(()=>panel.locator(".pc-equipment-warning").isVisible(),Boolean,"restored unknown operation is reachable through its visible equipment verification entry");
  assert.equal(await page.locator("#engineering-equipment-view").isVisible(),true,"the pending operation is reachable without a locked setup button or hidden-DOM click");
  await until(()=>panel.locator(".pc-equipment-warning").textContent(),text=>text.includes(unknownId),"refresh preserves the original unknown operation ID");
  assert.equal(writes.length,2,"refresh cannot retry the committed second device or start the third");assert.equal(queries.length,0,"refresh cannot automatically query or continue a batch");
  const receipt=await clickApi('#equipment-management-root button:text-is("查询原保存操作")',"/api/v1/equipment/operations","GET");
  assert.equal(receipt.operationId,unknownId);await until(()=>panel.getByRole("status").first().textContent(),text=>text.includes("已保存"),"original receipt resolves the unknown device and reloads its real directory");
  await until(()=>panel.getByRole("button",{name:"新建设备",exact:true}).isEnabled(),Boolean,"original operation settled without continuing the batch");
  assert.deepEqual(queries,[unknownId]);assert.equal(writes.length,2);assertStopped(await readDraft(context,origin));if(routeErrors.length)throw routeErrors[0];
  await page.screenshot({path:path.join(artifactDir(),"batch-original-operation-confirmed.png")});
  evidence.batchUnknown={optionalTemplateReceipt,optionalTemplateVersion:version,sourceTemplateVersion:{templateId:sourceVersion.templateId,versionId:sourceVersion.versionId},originalRequiredDeviceUnchanged:true,createReceipt,deviceIds:devices.map(d=>d.equipmentId),templateId:version.templateId,versionId:version.versionId,reportRows,unknownOperationId:unknownId,writes,queriedOperationIds:queries,restoredEquipmentAutomatically,restoredThroughVisibleEntry:true,refreshDidNotResubmit:true,thirdDeviceUnchanged:true,originalReceipt:receipt};saveEvidence();
  console.log("PASS: real SQL three-device template batch → first confirmed / second SQL committed but reply lost / third unsubmitted → refresh retains original operation → explicit original receipt query only, no retries or automatic continuation");
 }finally{await page.unroute(pattern,dropSecond);page.off("request",onRequest);}
}
async function createDraft({page,context,origin,clickApi,until}){
 const panel=page.locator("#equipment-management-root"),library=panel.getByLabel("工程设备模板库",{exact:true});
 await library.locator("summary").click();
 const original=await readDraft(context,origin),device=original.directory.equipment.find(d=>d.code==="E1-QF");
 assert.ok(device);evidence.originalDevice=device;
 const save=async()=>{const response=await clickApi('#equipment-management-root button:text-is("保存设备草稿")',"/api/v1/equipment/draft","PUT");await until(()=>panel.getByRole("status").first().textContent(),value=>value.includes("已保存"),"template save receipt and reloaded immutable directory");return response;};
 const editor=library.getByRole("textbox",{name:"工程模板定义JSON",exact:true});
 await library.getByRole("button",{name:"从所选设备复制定义",exact:true}).click();
 const definition=JSON.parse(await editor.inputValue());
 assert.equal(definition.pointBindings,undefined);assert.equal(definition.attributeValues,undefined);
 definition.name="E1现场开关模板";
 definition.roles=[{roleId:"position",slotId:device.slots[0].slotId,activeValue:true}];
 definition.suggestions=[{slotId:device.slots[0].slotId,alarm:{kind:"booleanEquals",severity:"warning",guidance:"核对现场位置",activationDelayMillis:0,recoveryDelayMillis:0,booleanValue:true},history:{schemaVersion:1,onValueChange:true,onQualityChange:true,periodicMillis:null,maximumGapMillis:null,floatDeadband:0,inputSource:"realtime"}}];
 await editor.fill(JSON.stringify(definition));
 const append=async()=>{await library.getByRole("button",{name:"校验并加入不可变版本到本地草稿",exact:true}).click();await library.getByText("不可变版本已加入本地目录；保存设备草稿后持久化，运行实例不会自动升级。",{exact:true}).waitFor();};
 await append();
 assert.equal((await readDraft(context,origin)).directory.projectTemplates,undefined,"local template edit is not persistence");
 evidence.createReceipt=await save();
 let stored=await readDraft(context,origin);const first=structuredClone(stored.directory.projectTemplates.versions[0]);
 assert.equal(stored.directory.equipment.find(d=>d.equipmentId===device.equipmentId).projectTemplate,undefined,"saving library does not adopt an instance");
 const select=library.getByRole("combobox",{name:"工程模板固定版本",exact:true}),group=library.getByRole("group",{name:"明确选择采用/升级目标（最多10台）",exact:true});
 const adopt=async(version,withSuggestions)=>{
  await select.selectOption(`${version.templateId}/${version.versionId}`);await group.getByRole("checkbox").first().check();
  await library.getByRole("checkbox",{name:"同步采用已绑定角色的普通告警/历史建议（新告警默认停用，已有历史保持）",exact:true}).setChecked(withSuggestions);
  await library.getByRole("button",{name:"预览选定设备采用/升级",exact:true}).click();
  const preview=library.getByRole("region",{name:"工程模板采用固定预览",exact:true});await preview.waitFor();
  assert.equal(await preview.getByRole("button",{name:"应用选定设备到本地草稿",exact:true}).isDisabled(),true);
  if(withSuggestions)assert.match(await preview.getByLabel("同步策略建议清单").textContent(),/已有历史|preserved/);
  await page.screenshot({path:path.join(artifactDir(),withSuggestions?"adoption-policy-preview.png":"upgrade-preview.png")});
  await preview.getByRole("checkbox").check();await preview.getByRole("button",{name:"应用选定设备到本地草稿",exact:true}).click();
  return save();
 };
 fs.mkdirSync(artifactDir(),{recursive:true});
 evidence.adoptReceipt=await adopt(first,true);stored=await readDraft(context,origin);
 let adopted=stored.directory.equipment.find(d=>d.equipmentId===device.equipmentId);
 assert.equal(adopted.projectTemplate.versionId,first.versionId);assert.deepEqual(adopted.pointBindings,device.pointBindings);assert.deepEqual(adopted.attributeValues,device.attributeValues);
 const rulesResponse=await context.request.get(`${origin}/api/v1/alarms/draft?projectId=${projectId}&revisionId=${revisionId}`);assert.equal(rulesResponse.status(),200);
 const rules=await rulesResponse.json();evidence.atomicRules=rules;
 assert.equal(rules.rules.length,1);assert.equal(rules.rules[0].enabled,false,"new policy advice does not enable a runtime alarm");assert.equal(rules.rules[0].rule.pointId,"loop-point");
 const points=await(await context.request.get(`${origin}/api/v1/draft-points/list?projectId=${projectId}&revisionId=${revisionId}`)).json();
 assert.equal(points.points[0].historyPolicy.inputSource,"realtime","existing point history policy is preserved");
 await library.getByRole("button",{name:"以此版本编辑新版本",exact:true}).click();const upgraded=JSON.parse(await editor.inputValue());
 upgraded.slots.push({slotId:"optional-temperature",name:"扩展温度",allowedPointTypes:["analog"],unit:"℃",required:false});
 await editor.fill(JSON.stringify(upgraded));await append();evidence.versionReceipt=await save();stored=await readDraft(context,origin);
 assert.deepEqual(stored.directory.projectTemplates.versions[0],first,"old definition bytes remain immutable");
 assert.equal(stored.directory.equipment.find(d=>d.equipmentId===device.equipmentId).projectTemplate.versionId,first.versionId,"new version never automatically upgrades an instance");
 const second=structuredClone(stored.directory.projectTemplates.versions[1]);evidence.upgradeReceipt=await adopt(second,false);stored=await readDraft(context,origin);
 adopted=stored.directory.equipment.find(d=>d.equipmentId===device.equipmentId);
 assert.equal(adopted.projectTemplate.versionId,second.versionId);assert.equal(adopted.slots.length,device.slots.length+1);assert.deepEqual(adopted.pointBindings,device.pointBindings);assert.deepEqual(adopted.attributeValues,device.attributeValues);
 const unpublished=await context.request.get(`${origin}/api/v1/equipment/published?projectId=${projectId}`);assert.equal(unpublished.status(),403,"template draft must leave runtime security closed");
 evidence.firstVersion=first;evidence.secondVersion=second;
 if(process.env.POWERCOMMSCADA_PROJECT_TEMPLATE_BATCH_UNKNOWN!=="0")await verifyTemplateBatchUnknown({page,context,origin,clickApi,until},second);
 evidence.draft=await readDraft(context,origin);evidence.draftComplete=true;saveEvidence();
 console.log("PASS: formal browser + MySQL immutable project template library → atomic disabled alarm suggestion + preserved history → explicit fixed-version upgrade with stable equipment/point/binding IDs; runtime remains closed before publication");
}
async function verifyPublished({page,context,origin,until,control}){
 const response=await context.request.get(`${origin}/api/v1/equipment/published?projectId=${projectId}`);assert.equal(response.status(),200);const body=await response.json();
 assert.equal(body.revisionId,revisionId);const device=body.directory.equipment.find(d=>d.equipmentId===evidence.originalDevice.equipmentId);
 assert.equal(device.slots.length,evidence.originalDevice.slots.length+1);assert.deepEqual(device.pointBindings,evidence.originalDevice.pointBindings);assert.deepEqual(device.attributeValues,evidence.originalDevice.attributeValues);
 assert.equal(body.directory.projectTemplates,undefined,"runtime payload exposes the frozen instance, not editable template internals");
 const browser=page.locator("#data-browser-root");await until(()=>browser.textContent(),value=>value.includes("loop-point")&&value.includes("当前有效"),"published upgraded template instance reads independent Forward sample");
 // A first snapshot establishes the live baseline and need not emit history.
 // Exercise the preserved policy with actual device changes before the outer
 // SELECT-only capture requires its history participant to be nonempty.
 const pointQuery=new URLSearchParams({projectId,nodeId:"loop-node",pointId:"loop-point"});
 for(const value of [false,true]){
  await control("update",{value});
  await until(async()=>{const response=await context.request.get(`${origin}/api/v1/realtime/points/latest?${pointQuery}`);assert.equal(response.status(),200);return response.json();},sample=>sample.availability==="current"&&sample.point?.value.value===value,"template instance follows the real device history change");
  const now=Math.floor(Date.now()/1000),query=new URLSearchParams({projectId,pointId:"loop-point",fromSeconds:String(now-3600),fromNanos:"0",throughSeconds:String(now+60),throughNanos:"0",limit:"100"});
  evidence.history=await until(async()=>{const response=await context.request.get(`${origin}/api/v1/history/points?${query}`);assert.equal(response.status(),200);return response.json();},result=>result.samples.some(sample=>sample.point?.value.kind==="singlePoint"&&sample.point.value.value===value),"preserved history policy commits the real device change");
 }
 assert.ok(evidence.history.samples.some(sample=>sample.point.value.value===false));
 assert.ok(evidence.history.samples.some(sample=>sample.point.value.value===true));
 await page.screenshot({path:path.join(artifactDir(),"published-live-point.png")});evidence.published=body;evidence.complete=true;saveEvidence();
 console.log("PASS: authorized formal publication → actual Forward Applied → trusted runtime upgraded equipment → physical slot realtime browser; template lifecycle browser acceptance complete");
}
module.exports={createDraft,verifyPublished,verifyTemplateBatchUnknown};
