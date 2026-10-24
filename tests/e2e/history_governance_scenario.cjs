"use strict";

// Shipped SCADA UI + real disposable MySQL/Forward/simulator only. No route
// interception, injected application state, synthetic historical rows or SQL
// ageing. One existing logical point has exactly one historical input policy.
const assert=require("node:assert/strict"),fs=require("node:fs"),path=require("node:path");
const {setTimeout:delay}=require("node:timers/promises");
const projectId="default-project",pointId="loop-point";
const historyRoot='section.pc-data-app[aria-label="历史数据浏览"]';
const taskRoot=`${historyRoot} details[aria-label="持久保留长任务"]`;
const tasksPath="/api/v1/history/retention/tasks";
const expectedSource=()=>process.env.POWERCOMMSCADA_LOOP_EVENTS==="1"?"events":"realtime";
const artifactDir=()=>process.env.POWERCOMMSCADA_HISTORY_GOVERNANCE_ARTIFACT_DIR||path.join("/tmp/powercommscada-history-governance-browser",expectedSource());
const evidence={schemaVersion:1,controlledApi:false,projectId,pointId,browserDeletedRows:"0",syntheticAgedRows:false};
function save(){fs.mkdirSync(artifactDir(),{recursive:true});fs.writeFileSync(path.join(artifactDir(),"result.json"),JSON.stringify(evidence,null,2)+"\n");}
async function clickJson(page,locator,pathname,method="GET"){
 const [response]=await Promise.all([page.waitForResponse(response=>new URL(response.url()).pathname===pathname&&response.request().method()===method,{timeout:30000}),locator.click()]);
 const body=await response.json();assert.equal(response.status(),200,`${pathname}: ${response.status()} ${JSON.stringify(body)}`);return body;
}
async function getJson(context,origin,pathname){const response=await context.request.get(origin+pathname);const body=await response.json();assert.equal(response.status(),200,`${pathname}: ${JSON.stringify(body)}`);return body;}
function typedSample(sample,source){const point=source==="events"?sample.event:sample.point;assert.ok(point);assert.equal(point.pointId,pointId);assert.equal(point.value.kind,"singlePoint");assert.equal(typeof point.value.value,"boolean");assert.ok(point.quality&&["good","suspect","bad"].includes(point.quality.validity));assert.match(point.receivedTime.seconds,/^-?\d+$/);assert.ok(Number.isInteger(point.receivedTime.nanos));if(point.sourceTime!==null){assert.ok(point.sourceTime);assert.match(point.sourceTime.seconds,/^-?\d+$/);assert.ok(Number.isInteger(point.sourceTime.nanos));assert.ok(["trusted","untrusted"].includes(point.sourceTime.trust));}return point;}
async function openPanel(panel){if(await panel.getAttribute("open")===null)await panel.locator(":scope > summary").click();}
async function enterHistory(page){await page.locator("#ops-tab-history").click();const app=page.locator(historyRoot);await app.waitFor({state:"visible"});await app.getByLabel("选择授权数据工程",{exact:true}).selectOption(projectId);return app;}

async function verifyPublished({page,context,origin,until,control}){
 fs.mkdirSync(artifactDir(),{recursive:true});const observedActions=[];
 const observe=request=>{if(request.method()==="POST"&&new URL(request.url()).pathname===tasksPath){const body=request.postDataJSON();observedActions.push({action:body.action,operationId:body.operationId||"",taskId:body.taskId||""});}};
 page.on("request",observe);
 try{
  evidence.expectedNonemptySource=expectedSource();
  // Only the real simulator changes value. History policy and source remain the
  // ones the root harness saved and published through the engineering UI.
  for(const value of [false,true,false]){await control("update",{value});await delay(250);}
  const now=Math.floor(Date.now()/1000),query=new URLSearchParams({projectId,pointId,fromSeconds:String(now-3600),fromNanos:"0",throughSeconds:String(now+60),throughNanos:"0",limit:"100"});
  evidence.persisted=await until(async()=>{const response=await context.request.get(`${origin}/api/v1/history/${expectedSource()==="events"?"events":"points"}?${query}`);return response.status()===200?response.json():null;},body=>body?.samples?.length>0,"real published history policy persisted simulator observations",30000);
  for(const sample of evidence.persisted.samples)typedSample(sample,expectedSource());
  let app=await enterHistory(page);const row=app.locator("tbody tr").filter({has:page.getByRole("button",{name:/^模拟开关/})});
  await row.getByRole("button",{name:"历史",exact:true}).click();const dialog=app.getByRole("dialog");await dialog.waitFor();
  const recentFrom=new Date((now-3600)*1000).toISOString().slice(0,10)+"T00:00",recentThrough=new Date((now+2*86400)*1000).toISOString().slice(0,10)+"T00:00";
  // A two-day window comfortably includes the real receive time in any local
  // test-host timezone; source device time remains the original September time.
  await dialog.getByLabel("历史起始时间",{exact:true}).fill(recentFrom);await dialog.getByLabel("历史结束时间",{exact:true}).fill(recentThrough);
  evidence.exports={};
  for(const source of ["realtime","events"]){
   await dialog.getByLabel("历史记录来源",{exact:true}).selectOption(source);
   const route=`/api/v1/history/${source==="events"?"events":"points"}`;
   const loaded=await clickJson(page,dialog.getByRole("button",{name:"查询历史",exact:true}),route);assert.equal(loaded.projectId,projectId);assert.equal(loaded.pointId,pointId);
   const [response,download]=await Promise.all([
    page.waitForResponse(response=>new URL(response.url()).pathname===route+"-export"&&response.request().method()==="GET",{timeout:30000}),
    page.waitForEvent("download",{timeout:30000}),
    dialog.getByRole("button",{name:"导出完整原始查询（JSON）",exact:true}).click()
   ]);
   const body=await response.json();assert.equal(response.status(),200,JSON.stringify(body));assert.equal(body.complete,true);assert.equal(body.snapshotConsistency,"repeatableRead");assert.equal(body.timeZone,"UTC");assert.equal(body.projectId,projectId);assert.equal(body.pointId,pointId);assert.equal(body.kind,source==="events"?"soe":"history");assert.equal(body.sampleCount,body.samples.length);assert.ok(body.pageCount>=1&&body.pageCount<=64);assert.ok(Buffer.byteLength(JSON.stringify(body))<=16*1024*1024);
   const filename=source==="events"?"soe-history-snapshot.json":"history-snapshot.json";assert.equal(download.suggestedFilename(),filename);const destination=path.join(artifactDir(),filename);await download.saveAs(destination);assert.deepEqual(JSON.parse(fs.readFileSync(destination,"utf8")),body,"the actual browser download contains the complete authorized API snapshot");
   if(source===expectedSource())assert.ok(body.sampleCount>0,"the fixture's actual selected input policy has nonempty export evidence");
   for(const sample of body.samples){const point=typedSample(sample,source);if(source==="events"){assert.ok(sample.event.eventId);assert.equal(sample.projectId,projectId);assert.ok(sample.nodeId&&sample.streamId);assert.equal(point.sourceTime.nanos,345000000,"CP56 source milliseconds must remain original");assert.notEqual(point.sourceTime.seconds,point.receivedTime.seconds,"receive time must not overwrite source time");}}
   evidence.exports[source]={sampleCount:body.sampleCount,pageCount:body.pageCount,kind:body.kind,snapshotConsistency:body.snapshotConsistency,filename};
   await dialog.screenshot({path:path.join(artifactDir(),source+"-export.png")});
  }
  // The actual singlePoint samples exercise typed, discrete bucket segments.
  // Read a window longer than H1's 31 days under H2's 512-bucket budget.
  await dialog.getByLabel("历史记录来源",{exact:true}).selectOption("realtime");await dialog.getByLabel("历史查询方式",{exact:true}).selectOption("aggregate");
  const aggregateFrom=new Date((now-365*86400)*1000).toISOString().slice(0,10)+"T00:00";
  await dialog.getByLabel("历史起始时间",{exact:true}).fill(aggregateFrom);await dialog.getByLabel("聚合分桶秒数",{exact:true}).fill("86400");await dialog.getByLabel("聚合断点间隔秒数",{exact:true}).fill("86400");
  const aggregate=await clickJson(page,dialog.getByRole("button",{name:"查询历史",exact:true}),"/api/v1/history/aggregate");assert.equal(aggregate.complete,true);assert.equal(aggregate.snapshotConsistency,"repeatableRead");assert.ok(BigInt(aggregate.through.seconds)-BigInt(aggregate.from.seconds)>31n*86400n);assert.ok(aggregate.buckets.length>31&&aggregate.buckets.length<=512);assert.match(aggregate.scannedCount,/^(0|[1-9][0-9]*)$/);
  assert.equal(aggregate.buckets.reduce((sum,bucket)=>sum+BigInt(bucket.count),0n),BigInt(aggregate.scannedCount));
  for(const bucket of aggregate.buckets){assert.equal(bucket.missing,bucket.count==="0");assert.equal(bucket.segments.reduce((sum,segment)=>sum+BigInt(segment.count),0n),BigInt(bucket.count));for(const segment of bucket.segments){assert.equal(segment.numeric,false,"singlePoint buckets retain their discrete type");assert.equal(segment.minimum,null);assert.equal(segment.maximum,null);for(const original of segment.representatives)typedSample(original,"realtime");}}
  if(expectedSource()==="realtime")assert.ok(BigInt(aggregate.scannedCount)>0n);else assert.equal(aggregate.scannedCount,"0","events policy does not duplicate ordinary point history");
  evidence.aggregate={scannedCount:aggregate.scannedCount,bucketCount:aggregate.buckets.length,from:aggregate.from,through:aggregate.through,complete:aggregate.complete};await dialog.screenshot({path:path.join(artifactDir(),"typed-large-window-aggregate.png")});

  const legacy=dialog.locator('details.pc-data-retention');await openPanel(legacy);
  const legacyHead=await clickJson(page,legacy.getByRole("button",{name:"检查保留与水位",exact:true}),"/api/v1/history/retention");assert.equal(legacyHead.result.enabled,false);assert.equal(legacyHead.result.cleanupEligible,false);evidence.legacyProtection=legacyHead.result;
  await dialog.getByRole("button",{name:"关闭历史侧栏",exact:true}).click();
  let panel=page.locator(taskRoot);await openPanel(panel);await panel.getByLabel("保留任务逻辑点ID",{exact:true}).fill(pointId);
  let head=await clickJson(page,panel.getByRole("button",{name:"检查持久水位与保护",exact:true}),tasksPath);assert.equal(head.policy.payload.enabled,false);assert.equal(head.candidate.rows,"0");assert.equal(head.cleanupEligible,false);assert.ok(head.blockers.includes("RETENTION_DISABLED"));assert.ok(head.blockers.includes("NO_ELIGIBLE_PREFIX"));
  if(head.producerProtection)assert.deepEqual(Object.keys(head.producerProtection).sort(),["state","protectedFrom","minimumAcceptedAt","unclean","lastFailureCode"].sort());evidence.defaultProtection=head;
  await panel.screenshot({path:path.join(artifactDir(),"retention-default-disabled.png")});
  await panel.getByLabel("显式启用此目标保留策略",{exact:true}).check();await panel.getByLabel("持久保留天数",{exact:true}).fill("1");await panel.getByLabel("保留清理每秒行数",{exact:true}).fill("100");await panel.getByLabel("我已核对真实目标、保留期限、限速和当前保护证据",{exact:true}).check();
  const configured=await clickJson(page,panel.getByRole("button",{name:"保存持久保留策略",exact:true}),tasksPath,"POST");assert.ok(configured.operationId);assert.equal(configured.result.payload.enabled,true);evidence.configure=configured;
  head=await clickJson(page,panel.getByRole("button",{name:"检查持久水位与保护",exact:true}),tasksPath);assert.equal(head.policy.payload.enabled,true);assert.equal(head.candidate.rows,"0");assert.equal(head.cleanupEligible,false);assert.ok(head.blockers.includes("NO_ELIGIBLE_PREFIX"));evidence.enabledProtection=head;
  await panel.getByLabel("我已核对真实目标、保留期限、限速和当前保护证据",{exact:true}).check();
  const created=await clickJson(page,panel.getByRole("button",{name:"创建固定范围保留任务",exact:true}),tasksPath,"POST");assert.equal(created.record.payload.state,"prepared");assert.equal(created.record.payload.committedRows,"0");assert.equal(created.record.payload.chunkOrdinal,"0");assert.equal(created.activeChunk,null);assert.equal(created.reconciliationRequired,false);evidence.taskCreated=created;
  await until(()=>panel.getByRole("button",{name:"显式启动原保留任务",exact:true}).isDisabled(),Boolean,"fresh data and current protection prevent UI cleanup start");
  assert.match(await panel.textContent(),/0 行 \/ 0 字节/);await panel.screenshot({path:path.join(artifactDir(),"retention-prepared-zero-progress.png")});
  // Remount the actual module. sessionStorage carries only original identity;
  // it must not automatically restart, resume, or create a replacement task.
  await page.locator("#ops-tab-realtime").click();app=await enterHistory(page);panel=page.locator(taskRoot);await openPanel(panel);assert.equal(await panel.getByLabel("持久保留原任务ID",{exact:true}).inputValue(),created.taskId);
  const queried=await clickJson(page,panel.getByRole("button",{name:"查询原保留任务",exact:true}),tasksPath);assert.equal(queried.taskId,created.taskId);assert.equal(queried.record.payload.state,"prepared");assert.equal(queried.record.payload.committedRows,"0");assert.equal(queried.record.payload.cutoff,created.record.payload.cutoff);assert.equal(queried.record.payload.actorId,created.record.payload.actorId);evidence.remountedTask=queried;
  const cancelled=await clickJson(page,panel.getByRole("button",{name:"取消原保留任务",exact:true}),tasksPath,"POST");assert.ok(cancelled.operationId);assert.equal(cancelled.taskId,created.taskId);assert.equal(cancelled.record.payload.state,"cancelled");assert.equal(cancelled.record.payload.committedRows,"0");assert.equal(cancelled.record.payload.cutoff,created.record.payload.cutoff);assert.equal(cancelled.record.payload.actorId,created.record.payload.actorId);evidence.cancelledTask=cancelled;
  const originalCommand=await getJson(context,origin,tasksPath+"?"+new URLSearchParams({projectId,operationId:cancelled.operationId}));assert.deepEqual(originalCommand.payload.result,cancelled);evidence.cancelCommandVerified=true;
  await panel.screenshot({path:path.join(artifactDir(),"retention-cancelled-original-task.png")});await panel.getByRole("button",{name:"结束原任务查询",exact:true}).click();
  // Leave the disposable project's newly configured policy safely disabled.
  head=await clickJson(page,panel.getByRole("button",{name:"检查持久水位与保护",exact:true}),tasksPath);await panel.getByLabel("显式启用此目标保留策略",{exact:true}).uncheck();await panel.getByLabel("我已核对真实目标、保留期限、限速和当前保护证据",{exact:true}).check();
  const disabled=await clickJson(page,panel.getByRole("button",{name:"保存持久保留策略",exact:true}),tasksPath,"POST");assert.equal(disabled.result.payload.enabled,false);evidence.disabledAgain=disabled;
  // If the real event policy populated a stream, display its actual consumer
  // watermarks. Never invent a node/stream when this fixture has no event input.
  const streams=legacyHead.result.consumerWatermarks||[];if(expectedSource()==="events")assert.ok(streams.length>0,"the events invocation must display a real persisted stream watermark");if(streams.length){const stream=streams.find(item=>item.nodeId==="loop-node")||streams[0];await panel.getByLabel("保留任务目标类型",{exact:true}).selectOption("eventInputs");await panel.getByLabel("保留任务节点ID",{exact:true}).fill(stream.nodeId);await panel.getByLabel("保留任务原始流ID",{exact:true}).fill(stream.streamId);
   const raw=await clickJson(page,panel.getByRole("button",{name:"检查持久水位与保护",exact:true}),tasksPath);assert.equal(raw.target.streamId,stream.streamId);assert.equal(raw.policy.payload.enabled,false);assert.equal(raw.cleanupEligible,false);assert.equal(raw.candidate.rows,"0");assert.equal(await panel.getByRole("table",{name:"当前工程持久消费者水位",exact:true}).count(),1);assert.ok(raw.dependencies.sourceNextSequence);assert.ok(raw.dependencies.consumers.every(consumer=>!Object.hasOwn(consumer,"checkpointBase64")));evidence.rawWatermarks=raw;await panel.screenshot({path:path.join(artifactDir(),"raw-consumer-watermarks.png")});
  }else evidence.rawWatermarksUnavailable="The actual selected point policy exposed no persisted raw event stream; the events invocation covers this path.";
  assert.equal(observedActions.filter(item=>["start","resume"].includes(item.action)).length,0,"protected fresh data never sends a cleanup start/resume");evidence.observedActions=observedActions;evidence.complete=true;save();
  console.log(`PASS: real ${expectedSource()} history → both authorized UI snapshot downloads → >31-day typed aggregation → default-off watermarks/candidate → explicit fixed prepared task/zero progress → remount read-only original query → audited original cancellation; browser deleted zero rows`);
 }catch(error){evidence.failure={message:error.message};save();throw error;}finally{page.off("request",observe);}
}
module.exports={verifyPublished};
