"use strict";

// Shipped UI + real SCADA/MySQL + independent Forward/simulator. Every business
// write is a UI action. Fixture controls only stop/start processes or update the
// real simulator; no route interception, injected state or business SQL writes.
const assert=require("node:assert/strict"),fs=require("node:fs"),path=require("node:path");
const {setTimeout:delay}=require("node:timers/promises");
const projectId="default-project",revisionId="loop-revision",nodeId="loop-node",pointId="loop-point",ruleId="loop-observation-mono";
const base="/api/v1/alarms/observation-recovery/";
const recoverySelector='#alarm-runtime-root details:has(> summary:text-is("完整观测区间的离线告警恢复"))';
const evidence={schemaVersion:1,controlledApi:false,projectId,revisionId,nodeId,pointId,ruleId};
const artifactDir=()=>process.env.POWERCOMMSCADA_OBSERVATION_MONO_ARTIFACT_DIR||"/tmp/powercommscada-observation-mono-browser";
function saveEvidence(){fs.mkdirSync(artifactDir(),{recursive:true});fs.writeFileSync(path.join(artifactDir(),"result.json"),JSON.stringify(evidence,null,2)+"\n");}
async function getJson(context,origin,pathname,waitForFence=false){const response=await context.request.get(origin+pathname);const body=await response.json();if(waitForFence&&[403,503].includes(response.status())){for(const key of ["states","boundaries","record","events"])assert.equal(Object.hasOwn(body,key),false,"a closed read fence cannot disclose business evidence");evidence.lastClosedRead={pathname,status:response.status(),code:body.code};return null;}assert.equal(response.status(),200,`${pathname}: ${response.status()} ${JSON.stringify(body)}`);return body;}
function assertCommandFree(status){assert.ok(Array.isArray(status.commandFrames),"fixture must expose actual received device command frames");assert.equal(status.commandFrames.length,0,"observation recovery must leave device control disabled");}
const sameCapture=(first,last)=>["streamId","captureId","monotonicEpoch","configRevision"].every(key=>first[key]===last[key]);
function boundMono(row){return row.timingPolicy==="observationMonoV1"&&row.monoBound===true&&row.monoRuleCount>0&&row.rawPrefixPersisted===true&&row.captureClosed===false&&row.configRevision===revisionId&&/^[1-9][0-9]*$/.test(row.nextSequence);}

async function readBoundaries({context,origin,afterBoundaryId="",waitForFence=false}){
 const query=new URLSearchParams({projectId,nodeId,limit:"100",...(afterBoundaryId?{afterBoundaryId}:{})});
 const body=await getJson(context,origin,base+"boundaries?"+query,waitForFence);if(!body)return null;
 assert.equal(body.projectId,projectId);assert.equal(body.nodeId,nodeId);assert.ok(Array.isArray(body.boundaries));assert.ok(body.boundaries.length<=100);return body;
}

// Public read helper for the root harness. It never creates a boundary, changes
// a consumer or infers capture continuity from a current point snapshot.
async function getBoundary({context,origin,after=null}){
 let cursor="",rows=[];
 for(let page=0;page<4;++page){const body=await readBoundaries({context,origin,afterBoundaryId:cursor,waitForFence:true});if(!body)return null;rows.push(...body.boundaries);if(!body.nextAfterBoundaryId)break;assert.notEqual(body.nextAfterBoundaryId,cursor);cursor=body.nextAfterBoundaryId;if(page===3)throw Error("More than 400 observation boundaries; use a smaller formal fixture");}
 const matching=rows.filter(row=>boundMono(row)&&(!after||row.boundaryId!==after.boundaryId&&sameCapture(after,row)&&row.monoRuleCount===after.monoRuleCount&&BigInt(row.nextSequence)>BigInt(after.nextSequence)));
 matching.sort((a,b)=>BigInt(a.nextSequence)<BigInt(b.nextSequence)?1:BigInt(a.nextSequence)>BigInt(b.nextSequence)?-1:a.boundaryId.localeCompare(b.boundaryId));
 return matching[0]||null;
}

async function createDraft({page,context,origin,clickApi,until}){
 fs.mkdirSync(artifactDir(),{recursive:true});
 const existing=await getJson(context,origin,`/api/v1/alarms/draft?projectId=${projectId}&revisionId=${revisionId}`);
 assert.equal(existing.projectId,projectId);assert.equal(existing.revisionId,revisionId);
 assert.equal(existing.rules.filter(record=>record.enabled).length,0,"the mono fixture must not mix enabled legacy rules");
 await page.locator("#engineering-nav-alarms").click();const panel=page.locator("#alarm-management-root");
 await until(()=>panel.getByRole("button",{name:"新建规则",exact:true}).isEnabled(),Boolean,"formal alarm editor has the shared current draft context");
 await panel.getByRole("button",{name:"新建规则",exact:true}).click();const form=panel.locator("form.pc-alarm-editor");
 for(const [label,value] of [["规则 ID",ruleId],["规则版本","v1"],["逻辑点 ID",pointId],["负责节点 ID",nodeId],["采集通道 ID","loop-channel"],["输入绑定 ID","loop-binding"]])await form.getByLabel(label,{exact:true}).fill(value);
 await form.getByLabel("告警计时策略",{exact:true}).selectOption("observationMonoV1");
 await form.getByText("条件",{exact:true}).locator("..").locator("select").selectOption("booleanEquals");
 await form.getByText("告警状态",{exact:true}).locator("..").locator("select").selectOption("true");
 await form.getByLabel("激活延时（毫秒）",{exact:true}).fill("500");await form.getByLabel("恢复延时（毫秒）",{exact:true}).fill("500");
 await form.getByLabel("启用规则",{exact:true}).check();await form.screenshot({path:path.join(artifactDir(),"mono-rule-draft.png")});
 evidence.createReceipt=await clickApi('#alarm-management-root button:text-is("保存草稿")',"/api/v1/alarms/draft","PUT");
 await until(()=>panel.getByRole("status").first().textContent(),text=>text.includes("已保存"),"explicit observation mono rule saved through the formal UI");
 const stored=await getJson(context,origin,`/api/v1/alarms/draft?projectId=${projectId}&revisionId=${revisionId}`),enabled=stored.rules.filter(record=>record.enabled);
 assert.equal(enabled.length,1);const saved=enabled[0];assert.equal(saved.rule.ruleId,ruleId);assert.equal(saved.enabled,true);
 assert.equal(saved.rule.schemaVersion,11);assert.equal(saved.rule.conditionSchemaVersion,3);assert.equal(saved.rule.timingPolicy,"observationMonoV1");
 assert.equal(saved.rule.kind,"booleanEquals");assert.equal(saved.rule.booleanValue,true);assert.equal(saved.rule.activationDelayMillis,500);assert.equal(saved.rule.recoveryDelayMillis,500);
 for(const [key,value] of Object.entries({projectId,configRevision:revisionId,nodeId,pointId,channelId:"loop-channel",bindingId:"loop-binding"}))assert.equal(saved.rule[key],value);
 evidence.draft=stored;evidence.draftComplete=true;saveEvidence();
 console.log("PASS: formal AlarmEditor creates one enabled original-observation mono Boolean rule with explicit 500ms activation/recovery delay; no enabled legacy rule mixed in");
}

async function readRule(context,origin){const body=await getJson(context,origin,`/api/v1/alarms/states?${new URLSearchParams({projectId,ruleId})}`,true);return body?.states.find(record=>record.rule.ruleId===ruleId)||null;}
function currentMono(record,value,active){
 const state=record?.state,proof=state?.observationEvidence,channel=record?.channelState;
 return record?.rule.ruleId===ruleId&&record.rule.timingPolicy==="observationMonoV1"&&state.synchronized===true&&state.indeterminate===false
  &&state.active===active&&state.pendingActive===null&&state.lastPoint?.value?.kind==="singlePoint"&&state.lastPoint.value.value===value
  &&state.lastPoint.quality.validity==="good"&&state.lastPoint.quality.freshness==="fresh"&&proof?.continuous===true&&proof.validity==="valid"
  &&record.nodeConnection?.status==="connected"&&channel?.status==="current"&&channel.evidence.channel.state==="running"
  &&channel.evidence.sessionEpoch===record.nodeConnection.sessionEpoch&&channel.evidence.channel.generation===state.lastPoint.sourceGeneration;
}
function assertOfflineTransitions(report,start,end){
 assert.equal(report.schemaVersion,2);assert.equal(report.timingPolicy,"observationMonoV1");assert.equal(report.projectId,projectId);assert.equal(report.nodeId,nodeId);
 assert.equal(report.startBoundaryId,start.boundaryId);assert.equal(report.endBoundaryId,end.boundaryId);assert.equal(report.streamId,start.streamId);
 assert.equal(report.fromSequence,start.nextSequence);assert.equal(report.throughSequence,end.nextSequence);assert.equal(report.candidateComplete,true);assert.equal(report.rawInputComplete,true);
 assert.ok(report.knownRuleCount>0);assert.equal(report.indeterminateRuleCount,0);assert.deepEqual(report.blockers,[]);assert.equal(report.targetCommitted,false);assert.equal(report.recoveryOnly,true);
 const states=report.states.filter(record=>record.rule.ruleId===ruleId);assert.equal(states.length,1);assert.equal(states[0].state.indeterminate,false);assert.equal(states[0].state.active,false);
 const transitions=report.transitions.map(record=>record.transition).filter(transition=>transition.ruleId===ruleId);
 assert.deepEqual(transitions.map(transition=>transition.kind),["activated","recovered"],"the real offline true/false interval must reconstruct one delayed occurrence and recovery");
 assert.equal(transitions[0].occurrenceId,transitions[1].occurrenceId);assert.ok(transitions[0].occurrenceId);assert.ok(BigInt(transitions[0].sequence)<BigInt(transitions[1].sequence));
 for(const transition of transitions){
  assert.equal(transition.configRevision,revisionId);assert.equal(transition.projectId,projectId);assert.equal(transition.pointId,pointId);assert.equal(transition.operatorId,"");
  assert.ok(BigInt(transition.sequence)>=BigInt(start.nextSequence)&&BigInt(transition.sequence)<BigInt(end.nextSequence));
  const proof=transition.observationEvidence;assert.ok(proof);assert.equal(proof.streamId,start.streamId);assert.equal(proof.captureId,start.captureId);assert.equal(proof.monotonicEpoch,start.monotonicEpoch);assert.equal(proof.rawSequence,transition.sequence);
  assert.equal(proof.continuous,true);assert.equal(proof.validity,"valid");assert.equal(proof.condition,transition.kind==="activated"?"abnormal":"normal");assert.ok(proof.completedOrigin);
  assert.ok(BigInt(proof.monotonicNanos)-BigInt(proof.completedOrigin.monotonicNanos)>=500000000n,"delay proof must use at least 500ms of original node monotonic evidence");
  assert.ok(proof.operands.every(operand=>!Object.hasOwn(operand,"checkpointBase64")),"public evidence must not expose internal checkpoint bytes");
 }
 return transitions;
}

async function verifyPublished({page,context,origin,clickApi,until,control,restoreBrowser,enterRestoredWorkspace}){
 fs.mkdirSync(artifactDir(),{recursive:true});const holdMillis=Number(process.env.POWERCOMMSCADA_OBSERVATION_MONO_HOLD_MS||800);
 assert.ok(Number.isSafeInteger(holdMillis)&&holdMillis>=800&&holdMillis<=5000);evidence.holdMillis=holdMillis;
 const resumeBrowser=restoreBrowser||(()=>enterRestoredWorkspace("/ops"));assert.ok(typeof restoreBrowser==="function"||typeof enterRestoredWorkspace==="function","root harness supplies the actual authorized workspace restoration flow");
 try{
  assertCommandFree(await control("status"));await control("update",{value:false});
  evidence.baseline=await until(()=>readRule(context,origin),record=>record?.state.synchronized&&!record.state.indeterminate&&!record.state.active&&record.state.lastPoint?.value?.value===false,"actual false baseline and current mono rule",30000);
  assert.equal(evidence.baseline.rule.timingPolicy,"observationMonoV1");
  const start=await until(()=>getBoundary({context,origin}),Boolean,"first complete bound mono boundary from the actual published snapshot",30000);evidence.start=start;saveEvidence();
  evidence.beforeOutage=await control("status");assertCommandFree(evidence.beforeOutage);assert.equal(evidence.beforeOutage.clients,1);assert.equal(evidence.beforeOutage.forwardRunning,true);
  await control("scada-stop");const stopped=await control("status");assert.equal(stopped.clients,1);assert.equal(stopped.forwardRunning,true);assert.equal(stopped.deviceRunning,true);assertCommandFree(stopped);
  evidence.outageStartedAt=new Date().toISOString();await control("update",{value:true});await delay(holdMillis);await control("update",{value:false});await delay(holdMillis);
  evidence.offline=await control("status");assert.equal(evidence.offline.clients,1);assert.equal(evidence.offline.forwardRunning,true);assertCommandFree(evidence.offline);saveEvidence();
  await control("scada-start");await until(async()=>{try{return (await context.request.get(origin+"/api/v1/health")).status();}catch{return 0;}},status=>status===200,"SCADA restarted while the original Forward capture continues",30000);
  await resumeBrowser();
  const end=await until(()=>getBoundary({context,origin,after:start}),Boolean,"new bound mono boundary with the exact same Forward stream/capture/epoch",45000);assert.ok(sameCapture(start,end));evidence.end=end;saveEvidence();
  await page.locator("#ops-tab-alarms").click();const tools=page.locator("#ops-alarm-tools");if(await tools.getAttribute("open")===null)await tools.locator("summary").first().click();
  const runtime=page.locator("#alarm-runtime-root");await runtime.getByLabel("工程 ID",{exact:true}).fill(projectId);await clickApi('#alarm-runtime-root button:text-is("查询告警")',"/api/v1/alarms/states","GET");
  const recovery=page.locator(recoverySelector);if(await recovery.getAttribute("open")===null)await recovery.locator("summary").first().click();
  await recovery.getByLabel("Forward 节点",{exact:true}).fill(nodeId);let listed=await clickApi(`${recoverySelector} button:text-is("读取持久恢复边界")`,base+"boundaries","GET"),listedRows=[...listed.boundaries];
  for(let pageIndex=0;(!listedRows.some(row=>row.boundaryId===start.boundaryId)||!listedRows.some(row=>row.boundaryId===end.boundaryId))&&listed.nextAfterBoundaryId&&pageIndex<2;++pageIndex){listed=await clickApi(`${recoverySelector} button:text-is("读取下一批边界")`,base+"boundaries","GET");listedRows.push(...listed.boundaries);}
  assert.ok(listedRows.some(row=>row.boundaryId===start.boundaryId));assert.ok(listedRows.some(row=>row.boundaryId===end.boundaryId));
  await recovery.getByRole('combobox',{name:/^起始边界/}).selectOption(start.boundaryId);await recovery.getByRole('combobox',{name:/^结束边界/}).selectOption(end.boundaryId);
  assert.equal(await recovery.getByRole("button",{name:"生成隔离恢复候选",exact:true}).isEnabled(),true);await recovery.screenshot({path:path.join(artifactDir(),"mono-boundary-pair.png")});
  const report=await clickApi(`${recoverySelector} button:text-is("生成隔离恢复候选")`,base+"prepare","POST");evidence.report=report;saveEvidence();const transitions=assertOfflineTransitions(report,start,end);
  const reportView=recovery.getByRole("region",{name:"完整观测隔离恢复报告",exact:true});await reportView.waitFor();assert.match(await reportView.textContent(),/未知\s*0\s*条/);await recovery.screenshot({path:path.join(artifactDir(),"mono-isolated-report.png")});
  evidence.beforeInstallationCurrent=await until(()=>readRule(context,origin),record=>currentMono(record,false,false),"the current trusted session immediately before the explicit recovery installation",30000);saveEvidence();
  const installed=await clickApi(`${recoverySelector} button:text-is("授权安装已核对的候选状态")`,base+"install","POST");evidence.installation=installed;saveEvidence();
  assert.equal(installed.schemaVersion,2);assert.equal(installed.operationId,report.operationId);assert.equal(installed.projectId,projectId);assert.equal(installed.nodeId,nodeId);assert.equal(installed.sqlCommitted,true);assert.equal(installed.targetCommitted,true);assert.equal(installed.runtimeHandoffVerified,true);
  assert.equal(installed.requiresFreshSnapshot,true);assert.equal(installed.liveCurrent,false);assert.equal(installed.recoveryOnly,true);assert.equal(installed.installedThroughSequence,installed.consumerNextSequence);assert.ok(BigInt(installed.consumerNextSequence)>=BigInt(end.nextSequence));assert.ok(BigInt(installed.consumerRowVersion)>0n);
  assert.ok(Number.isSafeInteger(installed.coveredTailInputCount)&&installed.coveredTailInputCount>=0&&installed.coveredTailInputCount<=10000);
  await until(()=>recovery.getByRole("region",{name:"告警恢复安装收据",exact:true}).textContent(),text=>text.includes(installed.consumerNextSequence)&&text.includes("安装完成位置已持久确认"),"formal UI displays the verified persistent consumer position and installation handoff");
  const receipt=await until(()=>getJson(context,origin,base+"installation?"+new URLSearchParams({projectId,installationId:installed.installationId}),true),Boolean,"read the original durable SQL installation after the fresh-snapshot fence",30000);assert.equal(receipt.installationId,installed.installationId);assert.equal(receipt.operationId,report.operationId);assert.equal(receipt.sqlCommitted,true);assert.equal(receipt.consumerNextSequence,installed.consumerNextSequence);assert.equal(receipt.consumerRowVersion,installed.consumerRowVersion);evidence.persistedReceipt=receipt;
  // GET is the durable SQL receipt only. Its targetCommitted=false must not be
  // mistaken for a second activation or used to retry an already complete install.
  const original=await getJson(context,origin,base+"operation?"+new URLSearchParams({projectId,operationId:report.operationId}));assert.deepEqual(original,report);
  const now=Math.floor(Date.now()/1000),query=new URLSearchParams({projectId,pointId,ruleId,configRevision:revisionId,fromSeconds:String(now-3600),fromNanos:"0",throughSeconds:String(now+60),throughNanos:"0",timeBasis:"processed",limit:"100"});
  const history=await getJson(context,origin,"/api/v1/alarms/history?"+query);for(const transition of transitions)assert.equal(history.events.filter(row=>row.transition.transitionId===transition.transitionId).length,1,"each reconstructed original occurrence transition has exactly one durable history record");evidence.history=history;
  // A completed historical installation and its immutable stale SQL receipt do
  // not prove currentness. Require a new bound snapshot and a different trusted
  // session, then query the same public runtime API used by the shipped page.
  const freshBoundary=await until(()=>getBoundary({context,origin,after:end}),row=>row&&BigInt(row.nextSequence)>=BigInt(installed.consumerNextSequence),"a new bound original-input snapshot after recovery installation",45000);assert.ok(sameCapture(start,freshBoundary));evidence.postInstallationBoundary=freshBoundary;
  const fresh=await until(()=>readRule(context,origin),record=>currentMono(record,false,false)
   &&record.nodeConnection.sessionEpoch!==evidence.beforeInstallationCurrent.nodeConnection.sessionEpoch
   &&record.state.observationEvidence.streamId===start.streamId&&record.state.observationEvidence.captureId===start.captureId
   &&record.state.observationEvidence.monotonicEpoch===start.monotonicEpoch
   &&BigInt(record.state.observationEvidence.rawSequence)>=BigInt(freshBoundary.nextSequence)-1n,
   "same rule becomes synchronized/current only after the new trusted snapshot",30000);
  assert.equal(receipt.liveCurrent,false);assert.equal(receipt.runtimeHandoffVerified,false);assert.equal(receipt.targetCommitted,false);
  assert.ok(receipt.states.every(record=>record.state.synchronized===false&&record.state.indeterminate===true),"the original SQL installation retains its historical stale projection while runtime becomes current");
  evidence.postInstallationCurrent=fresh;saveEvidence();
  // Exercise actual new device inputs, not a second install or a replay of the
  // historical occurrence. Both live transitions must preserve their own ID.
  await control("update",{value:true});
  const liveActive=await until(()=>readRule(context,origin),record=>currentMono(record,true,true)
   &&record.nodeConnection.sessionEpoch===fresh.nodeConnection.sessionEpoch
   &&BigInt(record.state.observationEvidence.rawSequence)>BigInt(fresh.state.observationEvidence.rawSequence)
   &&BigInt(record.state.rowVersion)>BigInt(fresh.state.rowVersion),"a real new input is processed after the recovery handoff",30000);
  assert.ok(liveActive.state.occurrenceId);assert.notEqual(liveActive.state.occurrenceId,transitions[0].occurrenceId,"new live input has a distinct occurrence from the reconstructed offline event");evidence.postInstallationLiveActive=liveActive;saveEvidence();
  await control("update",{value:false});
  const liveRecovered=await until(()=>readRule(context,origin),record=>currentMono(record,false,false)
   &&record.nodeConnection.sessionEpoch===fresh.nodeConnection.sessionEpoch
   &&record.state.occurrenceId===liveActive.state.occurrenceId
   &&BigInt(record.state.observationEvidence.rawSequence)>BigInt(liveActive.state.observationEvidence.rawSequence)
   &&BigInt(record.state.rowVersion)>BigInt(liveActive.state.rowVersion),"the new live occurrence recovers with its original identity",30000);evidence.postInstallationLiveRecovered=liveRecovered;
  const through=Math.floor(Date.now()/1000)+60;query.set("throughSeconds",String(through));
  const finalHistory=await until(()=>getJson(context,origin,"/api/v1/alarms/history?"+query,true),body=>body&&["activated","recovered"].every(kind=>body.events.some(row=>row.transition.occurrenceId===liveActive.state.occurrenceId&&row.transition.kind===kind)),"new live transitions are durably queryable without replaying the historical pair",15000);
  for(const transition of transitions)assert.equal(finalHistory.events.filter(row=>row.transition.transitionId===transition.transitionId).length,1,"fresh snapshot and new live input cannot duplicate either recovered historical transition");
  const liveTransitions=finalHistory.events.map(row=>row.transition).filter(transition=>transition.occurrenceId===liveActive.state.occurrenceId);
  assert.equal(liveTransitions.length,2);assert.deepEqual(liveTransitions.map(transition=>transition.kind).sort(),["activated","recovered"]);
  assert.equal(new Set(liveTransitions.map(transition=>transition.transitionId)).size,2);
  for(const transition of liveTransitions){assert.ok(!transitions.some(original=>original.transitionId===transition.transitionId));assert.ok(BigInt(transition.sequence)>=BigInt(installed.consumerNextSequence));assert.equal(transition.observationEvidence.captureId,start.captureId);}
  evidence.postInstallationHistory=finalHistory;
  const unchangedReceipt=await getJson(context,origin,base+"installation?"+new URLSearchParams({projectId,installationId:installed.installationId}));assert.deepEqual(unchangedReceipt,receipt,"current live state never rewrites the original installation receipt");evidence.receiptUnchangedAfterNewLiveInputs=true;
  evidence.after=await control("status");assertCommandFree(evidence.after);assert.equal(evidence.after.clients,1);assert.equal(evidence.after.forwardRunning,true);
  evidence.notificationCountersAvailable=false;evidence.notificationClaim="No sound/notification count is claimed; the fixture exposes device command frames only.";
  await recovery.screenshot({path:path.join(artifactDir(),"mono-installation-receipt.png")});evidence.complete=true;saveEvidence();
  console.log("PASS: real mono rule → bound original capture → SCADA-only outage → offline delayed occurrence/recovery → UI isolation/install → fresh trusted snapshot/current rule → new live occurrence/recovery without duplicating historical transitions; immutable original receipt, zero actual device command frames");
 }catch(error){evidence.failure={message:error.message};saveEvidence();throw error;}
}

module.exports={createDraft,verifyPublished,getBoundary,readBoundaries};
