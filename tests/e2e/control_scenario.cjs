"use strict";
// Invoked by the disposable minimal-loop harness. All configuration and control
// writes use shipped UI/API paths; protocol mode controls only the loopback simulator.
const assert=require("node:assert/strict");
const fs=require("node:fs");
const path=require("node:path");
const {randomBytes}=require("node:crypto");
const projectId="default-project",revisionId="loop-revision",pointId="loop-point";
const protocol=process.env.POWERCOMMSCADA_CONTROL_PROTOCOL==="1";
const protocolFeedback=process.env.POWERCOMMSCADA_CONTROL_PROTOCOL_FEEDBACK==="1";
const mode=protocol?"protocol":"simulation";
const evidence={mode};
const artifactDir=()=>process.env.POWERCOMMSCADA_CONTROL_ARTIFACT_DIR || "/tmp/powercommscada-control-browser";
function saveEvidence(){const filename=process.env.POWERCOMMSCADA_CONTROL_ARTIFACT;if(!filename)return;fs.mkdirSync(path.dirname(filename),{recursive:true});fs.writeFileSync(filename,JSON.stringify(evidence,null,2)+"\n");}
function assertSafeView(command){assert.equal(Object.hasOwn(command.actor,"sessionId"),false);assert.equal(Object.hasOwn(command.approver,"sessionId"),false);assert.equal(command.target.executionMode,mode);assert.ok(Array.isArray(command.availableActions));}

async function createDraft({page,context,origin,clickApi,until}){
  if(process.env.POWERCOMMSCADA_CONTROL_BATCH2==="1")return require("./batch2_scenario.cjs").createDraft({page,context,origin,clickApi,until});
  if(protocolFeedback)return require("./protocol_feedback_scenario.cjs").createDraft({page,context,origin,clickApi,until});
  if(protocol || process.env.POWERCOMMSCADA_AUTOMATIC_SCENES==="1")await require("./equipment_scenario.cjs").createDraft({page,context,origin,clickApi,until});
  await page.locator("#engineering-nav-control").click();const panel=page.locator("#control-management-root");
  await until(()=>panel.getByRole("button",{name:"新增目标",exact:true}).isEnabled(),value=>value,"control target draft loads with current authorization");
  const before=await context.request.get(`${origin}/api/v1/control/targets?projectId=${projectId}&revisionId=${revisionId}`);assert.equal(before.status(),200);evidence.draftBefore=await before.json();assert.equal(evidence.draftBefore.targetSet.targets.length,0);
  for(const approvalRequired of [false,true]){
    await panel.getByRole("button",{name:"新增目标",exact:true}).click();
    if(protocol){
      await panel.getByRole("button",{name:"读取设备目录",exact:true}).click();
      const equipment=panel.getByLabel(/^选择设备/);await equipment.waitFor();
      await until(()=>equipment.locator("option").count(),n=>n>1,"equipment directory loaded");
      await equipment.selectOption({index:1});await panel.getByLabel(/^设备关联点/).selectOption(pointId);
      await panel.getByLabel(/^执行方式/).selectOption("protocol");
      await panel.getByLabel("命令通道 ID",{exact:true}).fill("loop-channel");
      await panel.getByLabel("命令 IOA",{exact:true}).fill("500");
    }
    for(const [label,value]of Object.entries({"负责节点 ID":"loop-node","逻辑点 ID":pointId,"目标绑定 ID":"loop-binding","来源代次":"1"}))await panel.getByLabel(label,{exact:true}).fill(value);
    const approval=panel.getByLabel("要求另一身份审批",{exact:true});if(approvalRequired)await approval.check();else await approval.uncheck();await panel.getByLabel("工程发布后启用此目标",{exact:true}).check();
  }
  const sending=page.waitForRequest(request=>new URL(request.url()).pathname==="/api/v1/control/targets" && request.method()==="PUT");void sending.catch(()=>{});
  const stored=await clickApi('#control-management-root button:text-is("保存目标草稿")',"/api/v1/control/targets","PUT");evidence.saveRequest=(await sending).postDataJSON();evidence.draftAfter=stored;
  assert.equal(stored.targetSet.projectId,projectId);assert.equal(stored.targetSet.revisionId,revisionId);assert.equal(stored.targetSet.targets.length,2);assert.ok(stored.targetSet.targets.every(target=>target.enabled && target.executionMode===mode && target.pointId===pointId));
  evidence.directTargetId=stored.targetSet.targets.find(target=>!target.approvalRequired).targetId;evidence.dualTargetId=stored.targetSet.targets.find(target=>target.approvalRequired).targetId;
  assert.ok(evidence.saveRequest.operationId);assert.equal(evidence.saveRequest.expectedRowVersion,evidence.draftBefore.targetSet.rowVersion);
  const receipt=await context.request.get(`${origin}/api/v1/control/target-operations?projectId=${projectId}&operationId=${evidence.saveRequest.operationId}`);assert.equal(receipt.status(),200);evidence.saveReceipt=await receipt.json();assert.deepEqual(evidence.saveReceipt.targetSet,stored.targetSet);
  const unpublished=await context.request.get(`${origin}/api/v1/control/published-targets?projectId=${projectId}`);assert.equal(unpublished.status(),403,"target draft save has no trusted runtime security graph");
  const unpublishedBody=await unpublished.json();assert.equal(unpublishedBody.code,"SCOPE_CHANGED");
  for(const key of ["targetSet","runtime","capabilities","enabled","simulationOnly"])assert.equal(key in unpublishedBody,false,"closed runtime target response exposes no business payload");
  const commands=await context.request.get(`${origin}/api/v1/control/commands?projectId=${projectId}`);assert.equal(commands.status(),403);
  const commandsBody=await commands.json();assert.equal(commandsBody.code,"SCOPE_CHANGED");
  for(const key of ["commands","command","targetSet","runtime"])assert.equal(key in commandsBody,false,"closed runtime command response exposes no business payload");
  evidence.beforePublication={targets:{status:403,code:unpublishedBody.code},commands:{status:403,code:commandsBody.code},businessPayloadAbsent:true};
  await until(()=>panel.getByRole("button",{name:"保存目标草稿",exact:true}).isEnabled(),value=>!value,"committed target draft has no unsubmitted changes");fs.mkdirSync(artifactDir(),{recursive:true});await panel.getByRole("heading",{name:"控制目标",exact:true}).scrollIntoViewIfNeeded();await page.screenshot({path:path.join(artifactDir(),"editor.png"),fullPage:false});saveEvidence();
  if(process.env.POWERCOMMSCADA_AUTOMATIC_SCENES==="1")await require("./automatic_scene_scenario.cjs").configure({context,origin},evidence.directTargetId);
}

async function verifyPublished({page,context,origin,clickApi,until,control}){
  if(process.env.POWERCOMMSCADA_CONTROL_BATCH2==="1")return require("./batch2_scenario.cjs").verifyPublished({page,context,origin,clickApi,until,control});
  if(protocolFeedback)return require("./protocol_feedback_scenario.cjs").verifyPublished({page,context,origin,clickApi,until,control});
  if(process.env.POWERCOMMSCADA_AUTOMATIC_SCENES==="1")return require("./automatic_scene_scenario.cjs").verify({page,context,origin,until,control});
  const initialCommands=await context.request.get(`${origin}/api/v1/control/commands?projectId=${projectId}`);
  assert.equal(initialCommands.status(),200,"the published security graph permits actual command inventory before any request");
  const initialCommandsBody=await initialCommands.json();assert.deepEqual(initialCommandsBody.commands,[],"draft editing and publication must not create a command");
  evidence.beforeFirstCommand={status:200,commands:initialCommandsBody.commands};
  const readPublished=async()=>{const response=await context.request.get(`${origin}/api/v1/control/published-targets?projectId=${projectId}`);assert.equal(response.status(),200);return response.json();};
  const published=await until(readPublished,body=>body.runtime.some(item=>item.targetId===evidence.directTargetId && item.current),"published target gets trusted live simulation observation",20000);
  evidence.published=published;assert.equal(published.enabled,true);assert.equal(published.simulationOnly,!protocol);assert.equal(published.targetSet.revisionId,revisionId);
  const runtime=published.runtime.find(item=>item.targetId===evidence.directTargetId);assert.ok(runtime.availableActions.includes("control.request"));
  const pointUrl=`${origin}/api/v1/realtime/points/latest?projectId=${projectId}&nodeId=loop-node&pointId=${pointId}`;
  const pointBefore=await(await context.request.get(pointUrl)).json();
  await page.locator("#ops-tab-control").click();const panel=page.locator("#control-runtime-root");await panel.getByLabel("控制工程 ID",{exact:true}).fill(projectId);await panel.getByRole("button",{name:"读取工程",exact:true}).click();
  const choose=async id=>{await until(()=>panel.locator(".pc-control-target-list button").filter({hasText:id}).count(),value=>value===1,"published control target appears in runtime");await panel.locator(".pc-control-target-list button").filter({hasText:id}).click();};
  await choose(evidence.directTargetId);const prepare=panel.getByRole("button",{name:protocol?"核对并申请协议分闸":"核对并申请模拟分闸",exact:true});await until(()=>prepare.isEnabled(),value=>value,"authorized simulation control request is enabled");await prepare.click();
  const dialog=panel.getByRole("dialog",{name:protocol?"确认发送协议控制":"确认模拟控制申请",exact:true});await dialog.waitFor();const confirmText=await dialog.textContent();assert.ok(confirmText.includes(projectId) && confirmText.includes(revisionId) && confirmText.includes(protocol?"将发送设备命令":"模拟执行器"));
  const sending=page.waitForRequest(request=>new URL(request.url()).pathname==="/api/v1/control/commands" && request.method()==="POST");void sending.catch(()=>{});
  const created=await clickApi('#control-runtime-root button:text-is("确认申请")',"/api/v1/control/commands","POST");evidence.directRequest=(await sending).postDataJSON();evidence.directResponse=created;assertSafeView(created.command);assert.equal(created.command.target.targetId,evidence.directTargetId);
  const readCommand=async id=>{const response=await context.request.get(`${origin}/api/v1/control/commands?projectId=${projectId}&commandId=${id}`);assert.equal(response.status(),200);const body=await response.json();assert.equal(body.commands.length,1);assertSafeView(body.commands[0]);return body.commands[0];};
  const completed=await until(()=>readCommand(created.command.commandId),command=>command.status==="protocol_completed","authenticated Forward simulation receipt becomes durable protocol completion",20000);evidence.completed=completed;assert.notEqual(completed.status,"feedback_verified");
  await panel.getByLabel("查询控制命令 ID",{exact:true}).fill(completed.commandId);await clickApi('#control-runtime-root button:text-is("查询命令")',"/api/v1/control/commands","GET");await until(()=>panel.textContent(),value=>value.includes("协议已完成") && value.includes(completed.commandId),"runtime displays distinct protocol completion");
  assert.equal(await panel.getByRole("button",{name:"取消未发送命令",exact:true}).isEnabled(),false,"a transmitted command cannot be cancelled");
  const pointAfter=await(await context.request.get(pointUrl)).json();if(!protocol)assert.deepEqual(pointAfter.point.value,pointBefore.point.value,"simulation result never mutates the live IEC104 input");evidence.pointObservation={before:pointBefore.point.value,after:pointAfter.point.value,feedbackVerified:false};
  await panel.locator(".pc-control-state").last().screenshot({path:path.join(artifactDir(),"protocol-completed.png")});

  const me=await(await context.request.get(`${origin}/api/v1/auth/me`)).json();assert.ok(me.csrfToken);
  const temporaryPassword=randomBytes(24).toString("base64url"),reviewerPassword=randomBytes(24).toString("base64url");
  const administration=async payload=>{
    const kinds={createUser:["user","users","userId"],createRole:["role","roles","roleId"],createBinding:["binding","bindings","bindingId"]};
    const [entity,section,idName]=kinds[payload.operation] || [];assert.ok(entity,"only known reviewer setup writes are supported");
    const expected=payload[entity],id=expected[idName];assert.ok(id);
    // Exactly one write. An obsolete response stamp requires reading the same
    // known entity, never issuing the create again or accepting another 503.
    const response=await context.request.post(`${origin}/api/v1/iam/administration`,{headers:{Origin:origin,"X-CSRF-Token":me.csrfToken},data:{schemaVersion:1,projectId,...payload}});
    const body=await response.json();
    if(response.status()!==200){
      assert.equal(response.status(),503,`reviewer identity setup status: ${response.status()}`);
      assert.equal(body.code,"SCOPE_RESULT_UNKNOWN");
      for(const key of ["users","roles","bindings"])assert.equal(key in body,false);
    }
    const query=new URLSearchParams({schemaVersion:"1",projectId,section,limit:"100"});
    if(section==="users")query.set("search",expected.username);
    if(section==="bindings")query.set("userId",expected.subjectId);
    const stored=await until(async()=>{
      const lookup=await context.request.get(`${origin}/api/v1/iam/administration?${query}`),result=await lookup.json();
      if(lookup.status()!==200){assert.equal(lookup.status(),403);assert.equal(result.code,"SCOPE_CHANGED");return null;}
      assert.equal(result.schemaVersion,1);assert.equal(result.projectId,projectId);assert.ok(Array.isArray(result[section]));
      const matches=result[section].filter(item=>item[idName]===id);assert.ok(matches.length<=1);
      return matches[0] || null;
    },value=>Boolean(value),`read original ${section}/${id} after one reviewer setup write`,20000);
    assert.equal(stored[idName],id);assert.equal(stored.rowVersion,"1");assert.equal(stored.enabled,expected.enabled);
    if(entity==="user"){
      for(const key of ["username","displayName"])assert.equal(stored[key],expected[key]);
      assert.equal(stored.authzVersion,"1");assert.equal(stored.passwordChangeRequired,true);
    }else if(entity==="role"){
      assert.equal(stored.name,expected.name);
      assert.deepEqual([...stored.permissions].sort(),[...expected.permissions].sort());
      assert.deepEqual([...stored.delegablePermissions].sort(),[...expected.delegablePermissions].sort());
    }else{
      for(const key of ["subjectType","subjectId","roleId","scopeType","scopeId","validFrom","validUntil"])assert.equal(stored[key],expected[key]);
      assert.equal(stored.projectId,projectId);assert.equal(stored.scopeMatchPolicy,expected.scopeMatchPolicy || "exact_v1");
    }
    evidence.reviewerIdentitySetup ||= [];
    evidence.reviewerIdentitySetup.push({operation:payload.operation,entityId:id,postCount:1,
      postStatus:response.status(),resultUnknownVerified:response.status()===503,stored});
    saveEvidence();return stored;
  };
  const waitForScopeReady=()=>until(async()=>{
    const response=await context.request.get(`${origin}/api/v2/equipment/scope-installation?projectId=${projectId}`),body=await response.json();
    if(response.status()!==200){assert.equal(response.status(),403);assert.equal(body.code,"SCOPE_CHANGED");return null;}
    assert.equal(body.schemaVersion,2);assert.equal(body.projectId,projectId);return body;
  },value=>value?.runtimeReady===true && value.revisionId===revisionId,"current trusted graph is ready after reviewer IAM/password changes",20000);
  const reopenControl=async targetPage=>{
    await targetPage.bringToFront();
    if(!["/ops","/workspaces"].includes(new URL(targetPage.url()).pathname))await targetPage.goto(`${origin}/ops`);
    await until(async()=>{
      if(new URL(targetPage.url()).pathname==="/workspaces"){
        const entry=targetPage.locator('#workspace-list a[href="/ops"]');
        if(await entry.count()===1)await entry.click();
        return false;
      }
      const revalidate=targetPage.getByRole("button",{name:"重新核验并读取",exact:true});
      if(await revalidate.isVisible())await revalidate.click();
      return await targetPage.locator("#ops-tab-control").isVisible();
    },value=>value,"explicitly revalidated authorized operations workspace",20000);
    await targetPage.locator("#ops-tab-control").click();
    const controlPanel=targetPage.locator("#control-runtime-root");
    await controlPanel.getByLabel("控制工程 ID",{exact:true}).fill(projectId);
    const load=controlPanel.getByRole("button",{name:"读取工程",exact:true});
    await until(()=>load.isEnabled(),value=>value,"control directory read is available after context revalidation");
    await load.click();return controlPanel;
  };
  await administration({operation:"createUser",user:{userId:"control-reviewer",username:"controlreviewer",displayName:"隔离控制审批员",enabled:true},password:temporaryPassword});
  await administration({operation:"createRole",role:{roleId:"control-reviewer-role",name:"隔离模拟控制审批",permissions:["workspace.ops.enter","control.read","control.approve","point.read"],delegablePermissions:[],enabled:true}});
  await administration({operation:"createBinding",binding:{bindingId:"control-reviewer-binding",subjectType:"human_user",subjectId:"control-reviewer",roleId:"control-reviewer-role",scopeType:"project",scopeId:projectId,validFrom:"",validUntil:"",enabled:true}});
  const reviewerContext=await context.browser().newContext({ignoreHTTPSErrors:true}),reviewer=await reviewerContext.newPage();
  try{
    const reviewerApi=async(selector,route)=>{const waiting=reviewer.waitForResponse(response=>new URL(response.url()).pathname===route && response.request().method()==="POST");void waiting.catch(()=>{});await reviewer.locator(selector).click();const response=await waiting;assert.equal(response.status(),200,await response.text());return response.json();};
    await reviewer.goto(`${origin}/login`);await reviewer.locator("#username").fill("controlreviewer");await reviewer.locator("#password").fill(temporaryPassword);const restricted=await reviewerApi("#login-button","/api/v1/auth/login");assert.equal(restricted.user.passwordChangeRequired,true);assert.equal(restricted.availableWorkspaces.length,0);
    await reviewer.locator("#current-password").fill(temporaryPassword);await reviewer.locator("#new-password").fill(reviewerPassword);await reviewer.locator("#confirm-password").fill(reviewerPassword);await reviewerApi("#save-password-button","/api/v1/auth/password");await reviewer.locator("#username").fill("controlreviewer");await reviewer.locator("#password").fill(reviewerPassword);const secondLogin=await reviewerApi("#login-button","/api/v1/auth/login");assert.equal(secondLogin.user.userId,"control-reviewer");assert.equal(secondLogin.availableWorkspaces.length,1);
    await waitForScopeReady();
    const reviewPanel=await reopenControl(reviewer);
    await reopenControl(page);
    if(control){await control("update",{value:false});await until(async()=>await(await context.request.get(pointUrl)).json(),state=>state.availability==="current" && state.point?.value.value===false,"fresh independent IEC104 observation before dual approval request");}
    await choose(evidence.dualTargetId);await until(()=>prepare.isEnabled(),value=>value,"dual approval target request is enabled");await prepare.click();const dual=await clickApi('#control-runtime-root button:text-is("确认申请")',"/api/v1/control/commands","POST");assert.equal(dual.command.status,"awaiting_approval");assertSafeView(dual.command);evidence.awaitingApproval=dual.command;
  const selfApproval=await context.request.post(`${origin}/api/v1/control/approve`,{headers:{Origin:origin,"X-CSRF-Token":me.csrfToken},data:{schemaVersion:1,projectId,commandId:dual.command.commandId,expectedRowVersion:dual.command.rowVersion}});assert.equal(selfApproval.status(),403);evidence.selfApproval={status:selfApproval.status(),body:await selfApproval.json()};assert.equal(evidence.selfApproval.body.code,"CONTROL_SELF_APPROVAL_FORBIDDEN");
  await panel.getByLabel("查询控制命令 ID",{exact:true}).fill(dual.command.commandId);await clickApi('#control-runtime-root button:text-is("查询命令")',"/api/v1/control/commands","GET");assert.equal(await panel.getByRole("button",{name:"核对并审批",exact:true}).isEnabled(),false,"requester cannot approve own command in the shipped UI");
    await reopenControl(reviewer);
    await reviewPanel.getByLabel("查询控制命令 ID",{exact:true}).fill(dual.command.commandId);await reviewPanel.getByRole("button",{name:"查询命令",exact:true}).click();const approvalButton=reviewPanel.getByRole("button",{name:"核对并审批",exact:true});await until(()=>approvalButton.isEnabled(),value=>value,"other current identity receives target-scoped approval capability");await approvalButton.click();await reviewer.getByRole("dialog",{name:"确认审批此命令",exact:true}).waitFor();const approving=reviewer.waitForResponse(response=>new URL(response.url()).pathname==="/api/v1/control/approve" && response.request().method()==="POST");void approving.catch(()=>{});await reviewPanel.getByRole("button",{name:"确认审批",exact:true}).click();const approvedResponse=await approving;assert.equal(approvedResponse.status(),200,await approvedResponse.text());evidence.approvalResponse=await approvedResponse.json();assertSafeView(evidence.approvalResponse.command);
    const dualCompleted=await until(()=>readCommand(dual.command.commandId),command=>command.status==="protocol_completed","two distinct authenticated identities produce durable simulation protocol completion",20000);assert.equal(dualCompleted.approver.actorId,"control-reviewer");assert.notEqual(dualCompleted.actor.actorId,dualCompleted.approver.actorId);evidence.dualCompleted=dualCompleted;
    await reviewPanel.locator(".pc-control-state").last().screenshot({path:path.join(artifactDir(),"dual-approval.png")});
    if(control){await control("update",{value:true});await until(async()=>await(await context.request.get(pointUrl)).json(),state=>state.availability==="current" && state.point?.value.value===true,"fresh independent IEC104 observation before cancellation request");}
    await reopenControl(page);await choose(evidence.dualTargetId);
    await until(()=>prepare.isEnabled(),value=>value,"original requester can create a separate pending command");await prepare.click();const next=await clickApi('#control-runtime-root button:text-is("确认申请")',"/api/v1/control/commands","POST");assert.equal(next.command.status,"awaiting_approval");evidence.pendingCancellation=next.command;
    await panel.getByLabel("查询控制命令 ID",{exact:true}).fill(next.command.commandId);await clickApi('#control-runtime-root button:text-is("查询命令")',"/api/v1/control/commands","GET");
  const cancel=panel.getByRole("button",{name:"取消未发送命令",exact:true});await until(()=>cancel.isEnabled(),value=>value,"currently authorized pending command may be cancelled");await cancel.click();const cancelled=await clickApi('#control-runtime-root button:text-is("确认取消")',"/api/v1/control/cancel","POST");assert.equal(cancelled.command.status,"cancelled");evidence.cancelled=cancelled.command;
  const retained=await readCommand(next.command.commandId);assert.equal(retained.status,"cancelled");assert.equal(retained.actor.actorId,next.command.actor.actorId);evidence.cancelledRetained=retained;
  await until(()=>panel.textContent(),value=>value.includes("发送前已取消"),"runtime renders durable pre-send cancellation");await panel.locator(".pc-control-state").last().screenshot({path:path.join(artifactDir(),"cancelled.png")});saveEvidence();
  if(protocol){
    const status=await control("status");evidence.wire=status.commandFrames;
    assert.equal(evidence.wire.length,4,"two approved commands each select then execute; rejected self-approval and cancellation send no frames");
    evidence.wire.forEach((item,i)=>{assert.equal(item.type,45);assert.equal(item.ioa,500);const frame=Buffer.from(item.frame,"hex");assert.equal(frame[15]&0x80,i%2===0?0x80:0);assert.equal(frame[15]&1,0);});
    saveEvidence();
    console.log("PASS: independent SCADA/Forward browser protocol control, two identities, four IEC104 select/execute frames, self-approval rejection and pre-send cancellation");
  }
  else console.log("PASS: real MySQL/browser control target draft → publication → authenticated Forward simulation protocol completion → distinct identity browser approval → safe HTTP view → self-approval rejected → pending cancellation; live point unchanged");
  }finally{await reviewerContext.close();}
}
async function verifyRetained({context,origin,control}){
  if(process.env.POWERCOMMSCADA_CONTROL_BATCH2==="1")return require("./batch2_scenario.cjs").verifyRetained({context,origin,control});
  if(protocolFeedback)return require("./protocol_feedback_scenario.cjs").verifyRetained({context,origin,control});
  if(!protocol)return;
  evidence.afterRestart=[];
  for(const previous of [evidence.completed,evidence.dualCompleted,evidence.cancelled]){
    const response=await context.request.get(`${origin}/api/v1/control/commands?projectId=${projectId}&commandId=${previous.commandId}`);
    assert.equal(response.status(),200);const body=await response.json();assert.equal(body.commands.length,1);
    const command=body.commands[0];assertSafeView(command);assert.equal(command.status,previous.status);
    assert.equal(command.requestSha256,previous.requestSha256);assert.equal(command.rowVersion,previous.rowVersion);
    evidence.afterRestart.push(command);
  }
  assert.deepEqual((await control("status")).commandFrames,evidence.wire,"process restart must not replay commands");
  saveEvidence();console.log("PASS: protocol command completion/cancellation survives both service restarts without wire replay");
}
async function guarded(name,scenario,args){if(protocolFeedback)return scenario(args);try{return await scenario(args);}catch(error){fs.mkdirSync(artifactDir(),{recursive:true});try{await args.page.screenshot({path:path.join(artifactDir(),`${name}-failure.png`),fullPage:true});}catch{}saveEvidence();throw error;}}
module.exports={verifyRetained,createDraft:args=>guarded("editor",createDraft,args),verifyPublished:args=>guarded("runtime",verifyPublished,args)};
