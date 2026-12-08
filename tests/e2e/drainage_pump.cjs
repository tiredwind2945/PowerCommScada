"use strict";

const assert = require("node:assert/strict");
const {randomUUID,randomBytes} = require("node:crypto");
const fs = require("node:fs");
const {setTimeout: delay} = require("node:timers/promises");
const {testHelpers: {mutateIdentityOnce}} = require("./batch2_scenario.cjs");

const projectId = "default-project", nodeId = "loop-node";
const channelId = "well-channel", equipmentId = "well-pump", systemId = "well-automatic";
const pointSpecs = [
  ["pump-state", 1001, "水泵状态"], ["pump-feedback", 1002, "水泵独立运行反馈"],
  ["pump-remote", 1005, "远方许可"], ["pump-maintenance", 1006, "检修"],
  ["pump-fault", 1007, "故障"], ["well-high", 1008, "集水井高水位"]
];
const nanos = ({seconds,nanos}) => BigInt(seconds)*1000000000n+BigInt(nanos);

function pumpFramePair(frames, running) {
  assert.equal(frames.length,2);
  return frames.map((frame,index)=>{
    const bytes=Buffer.from(frame.frame,"hex");
    assert.equal(frame.type,45); assert.equal(frame.ioa,500);
    assert.equal(bytes[15]&0x80,index===0?0x80:0); assert.equal(bytes[15]&1,running?1:0);
    return {typeId:frame.type,ioa:frame.ioa,stage:index===0?"select":"execute",value:running};
  });
}

async function drainagePump({request, origin, control, until, devicePort, secondaryDevicePort, bootstrapPassword, loginPassword, evidencePath}) {
  let revisionId = "loop-revision", publicationId = "well-publication";
  const feedbackMode = process.env.POWERCOMMSCADA_DRAINAGE_PUMP_FEEDBACK || "normal";
  const interlock = process.env.POWERCOMMSCADA_DRAINAGE_PUMP_INTERLOCK || "none";
  const statisticsMode = process.env.POWERCOMMSCADA_DRAINAGE_PUMP_STATISTICS || "none";
  const statisticsEnabled = statisticsMode!=="none";
  const levelEnabled = process.env.POWERCOMMSCADA_WELL_LEVEL_ALARMS==="1";
  const terminalEnabled = process.env.POWERCOMMSCADA_WELL_TERMINAL==="1";
  const blockedReason = {local:"CONTROL_REMOTE_REQUIRED",maintenance:"CONTROL_MAINTENANCE_BLOCKED",fault:"CONTROL_FAULT_BLOCKED"}[terminalEnabled?"local":interlock];
  let csrf = "";
  async function api(method, path, data, allowed = [200]) {
    const response = await request.fetch(path, {method, data, headers:{Origin:origin, "X-CSRF-Token":csrf}});
    const body = await response.json();
    assert.ok(allowed.includes(response.status()), `${method} ${path}: ${response.status()} ${body.code || ""} ${body.message || ""}`);
    return body;
  }
  const credentials = password => ({schemaVersion:"1", username:"admin", password});
  const session = await api("POST", "/api/v1/auth/login", credentials(bootstrapPassword));
  csrf = session.csrfToken;
  if (session.user.passwordChangeRequired) {
    await api("POST", "/api/v1/auth/password", {schemaVersion:"1", currentPassword:bootstrapPassword, newPassword:loginPassword});
    csrf = (await api("POST", "/api/v1/auth/login", credentials(loginPassword))).csrfToken;
  }

  console.log("Starting isolated drainage project");
  const draft = {projectId,revisionId}, scope = new URLSearchParams(draft);
  const nodeDraft = {...draft,nodeId};
  await api("POST", "/api/v1/draft-revisions", {schemaVersion:"1",...draft,expectedActiveRevisionId:null,
    expectedProjectRowVersion:"1",changeNote:"隔离模拟：一井一泵"}, [201]);
  await api("POST", "/api/v1/draft-channels", {schemaVersion:"1",...nodeDraft,channelId,expectedRevisionRowVersion:"1",enabled:true,
    iec104Client:{schemaVersion:1,configType:"iec104Client",remoteAddress:"127.0.0.1",port:devicePort,localAddress:"",
      commonAddress:1,stationTimeZone:"UTC",autoReconnect:true,reconnectIntervalMs:200,automaticGeneralInterrogation:true}}, [201]);
  for (const [pointId, ioa, name] of pointSpecs) {
    const currentDraft = await api("GET", "/api/v1/draft-points/list?"+scope);
    await api("POST", "/api/v1/draft-points", {schemaVersion:"1",...draft,pointId,name,type:"single_point",unit:"",
      expectedRevisionRowVersion:currentDraft.revisionRowVersion,iec104Inputs:[{bindingId:pointId+"-in",channelId,ioa,typeId:1,enabled:true}],
      historyPolicy:pointId==="pump-feedback"?{schemaVersion:1,onValueChange:true,onQualityChange:true,periodicMillis:null,
        maximumGapMillis:null,floatDeadband:0,inputSource:"realtime"}:null}, [201]);
  }
  if (feedbackMode==="late"||levelEnabled) {
    const engineering="/api/v1/engineering/setup";
    const state=await api("GET",engineering+"?"+scope);
    await api("POST",engineering+"?projectId="+projectId,{schemaVersion:"1",...draft,operationId:randomUUID(),
      expectedSetupRowVersion:state.setupRowVersion,expectedRevisionRowVersion:state.revisionRowVersion,
      setup:{schemaVersion:1,projectId,scheme:"auxiliary",sources:[],drawings:[],resolutions:{},historyRecordingEnabled:true}});
  }

  const catalog = await api("GET", "/api/v1/equipment/draft?"+scope);
  const stationId = "sim-station", floorId = "basement", areaId = "well-1", directory = catalog.directory;
  directory.stations = [{stationId,name:"隔离模拟站",code:"SIM",description:""}];
  directory.areas = [{areaId:floorId,stationId,parentAreaId:"",type:"floor",name:"地下一层",code:"B1",description:"",sortOrder:1},
    {areaId,stationId,parentAreaId:floorId,type:"room",name:"1 号集水井",code:"W1",description:"",sortOrder:1}];
  directory.equipment = [{equipmentId,stationId,areaId,name:"1 号排水泵",category:"pump",code:"P1",description:"",
    configurationStatus:"ready",attributeDefinitions:[],attributeValues:[],
    slots:pointSpecs.map(([slotId,,name])=>({slotId,name,allowedPointTypes:["single_point"],unit:"",required:true})),
    pointBindings:pointSpecs.map(([pointId])=>({bindingId:pointId+"-slot",slotId:pointId,pointId}))}];
  await api("PUT", "/api/v1/equipment/draft", {schemaVersion:1,...draft,operationId:randomUUID(),directory,
    expectedRevisionRowVersion:catalog.revisionRowVersion,expectedDirectoryRowVersion:catalog.rowVersion});

  const levelProfile = levelEnabled ? await require("../../tools/ops/well-level-alarms.cjs").provisionSimulatedWellLevel({
    api,projectId,revisionId,nodeId,levelPort:secondaryDevicePort,levelReconnectIntervalMs:8000,stationId,areaId
  }) : null;
  const waterProfile = terminalEnabled ? await require("../../tools/ops/well-water-signals.cjs").provisionSimulatedWaterSignals({
    api,projectId,revisionId,nodeId,channelId,stationId,areaId,floorId
  }) : null;

  const iam = payload => mutateIdentityOnce({context:{request},origin,until}, payload);
  const system = {systemId,displayName:"集水井模拟联动",nodeId:"",channelId:"",trustMode:"internal_rules",peerIdentity:"scada.rules",enabled:false};
  const created = await iam({operation:"createSystem",system});
  await iam({operation:"updateSystem",expectedRowVersion:created.rowVersion,system:{...system,enabled:true}});
  const roleId = "well-automatic-role";
  await iam({operation:"createRole",role:{roleId,name:"集水井模拟联动主体",permissions:["control.request","point.read"],delegablePermissions:[],enabled:true}});
  await iam({operation:"createBinding",binding:{bindingId:"well-automatic-binding",subjectType:"system",subjectId:systemId,roleId,
    scopeType:"project",scopeId:projectId,validFrom:"",validUntil:"",enabled:true}});

  let {targetSet} = await api("GET", "/api/v1/control/targets?"+scope);
  targetSet.targets = [true,false].map(start => ({
    targetId:start?"pump-start":"pump-stop",equipmentId,nodeId,pointId:"pump-state",targetBindingId:"pump-state-in",action:start?"start":"stop",
    parameterType:"none",minimum:"",maximum:"",approvalRequired:false,configRevision:revisionId,sourceGeneration:"1",enabled:true,executionMode:"protocol",
    protocolControl:{schemaVersion:1,kind:"iec104Single",channelId,commonAddress:1,ioa:500,close:start,selectBeforeExecute:true},
    feedback:{pointId:"pump-feedback",bindingId:"pump-feedback-in",sourceGeneration:"1",expectedValue:start,
      timeoutMillis:feedbackMode==="recovery"||statisticsMode==="cycle"||statisticsMode==="reconnect"?20000:5000},
    permissives:["remote","maintenance","fault"].map(role=>({role,pointId:"pump-"+role,bindingId:"pump-"+role+"-in",sourceGeneration:"1",expectedValue:role==="remote"}))
  }));
  targetSet.scenes = targetSet.targets.map(target=>({
    sceneId:"well-"+target.action,name:target.action==="start"?"高水位启泵":"水位恢复停泵",enabled:true,
    trigger:{kind:"pointBoolean",systemId,nodeId,pointId:"well-high",bindingId:"well-high-in",ruleId:"",value:String(target.action==="start")},
    steps:[{targetId:target.targetId,parameter:{type:"none",value:""}}]
  }));
  if (waterProfile) targetSet = require("../../tools/ops/well-water-signals.cjs").bindWellPumpAutomaticMode(targetSet,waterProfile,
    {startSceneId:"well-start",stopSceneId:"well-stop",sourceGeneration:"1",automaticValue:true});
  await api("PUT", "/api/v1/control/targets", {schemaVersion:1,...draft,expectedRowVersion:targetSet.rowVersion,
    expectedRevisionRowVersion:targetSet.revisionRowVersion,operationId:randomUUID(),targetSet});

  console.log("Saved the pump, water level, independent contacts and two edge-triggered scenes");
  async function publish() {
    const target = {projectId,revisionId,nodeId}, query = new URLSearchParams(target);
    const artifact = await api("GET","/api/v1/draft-artifacts?"+query);
    await api("POST","/api/v1/draft-artifacts",{schemaVersion:"1",...target,expectedRevisionRowVersion:artifact.revisionRowVersion,
      expectedArtifactRowVersion:artifact.artifactRowVersion},[200,201]);
    const source = await api("GET","/api/v1/publication-sources?"+query);
    await api("POST",source.activationRequired?"/api/v1/activation-tasks":"/api/v1/publication-tasks",{schemaVersion:"1",...target,publicationId,sourceRowVersion:source.sourceRowVersion,
      artifactRowVersion:source.artifactRowVersion,expectedActualRevision:source.expectedActualRevision},[201]);
    await until(()=>api("POST","/api/v1/publication-tasks/dispatch",{schemaVersion:"1",projectId,nodeId,publicationId},[202,409]),
      body=>!body.code,"isolated node accepts publication",30000);
    const task = await until(()=>api("GET","/api/v1/publication-tasks?"+new URLSearchParams({projectId,publicationId})),
      body=>["completed","failed"].includes(body.status),"pump configuration published",30000);
    assert.equal(task.status,"completed");
  }
  await publish();
  const statisticsEvidence = {};
  async function observationHead(previousId) {
    const active=status=>status.available&&status.databases.flatMap(db=>db.streams).find(s=>
      s.recordSchemaVersion===2&&s.captureOpen&&s.streamId!==previousId&&BigInt(s.ackNextSequence)>1n);
    const status=await until(()=>control("pump-observation-state"),active,"active acknowledged v2 raw-observation stream",30000);
    return active(status);
  }
  if (statisticsEnabled) {
    // Re-negotiate with the six actual IEC104 bindings from the newly applied revision.
    await control("forward-stop");
    await control("forward-start");
    statisticsEvidence.bootstrapStream=await observationHead();
    const project=(await api("GET","/api/v1/projects?limit=50")).projects.find(p=>p.projectId===projectId);
    assert.equal(project.activeRevisionId,revisionId);
    revisionId="pump-statistics-revision";publicationId="pump-statistics-publication";
    await api("POST","/api/v1/draft-revisions",{schemaVersion:"1",projectId,revisionId,expectedActiveRevisionId:project.activeRevisionId,
      expectedProjectRowVersion:project.rowVersion,changeNote:"隔离模拟：按独立泵触点统计运行"},[201]);
    if (feedbackMode==="late") {
      const cloned=new URLSearchParams({projectId,revisionId});
      const setup=await api("GET","/api/v1/engineering/setup?"+cloned);
      const {points}=await api("GET","/api/v1/draft-points/list?"+cloned);
      assert.equal(setup.setup.historyRecordingEnabled,true,"second auxiliary revision enables history recording");
      assert.equal(points.find(p=>p.pointId==="pump-feedback").historyPolicy.onValueChange,true);
    }
    const second=await api("GET","/api/v1/equipment/draft?"+new URLSearchParams({projectId,revisionId}));
    second.directory.equipment.find(e=>e.equipmentId===equipmentId).runtimeStatistics={schemaVersion:1,enabled:true,
      running:{slotId:"pump-feedback",valueKind:"singlePoint",activeValues:[true],inactiveValues:[false]}};
    await api("PUT","/api/v1/equipment/draft",{schemaVersion:1,projectId,revisionId,operationId:randomUUID(),directory:second.directory,
      expectedRevisionRowVersion:second.revisionRowVersion,expectedDirectoryRowVersion:second.rowVersion});
    await publish();
    statisticsEvidence.initialStream=await observationHead(statisticsEvidence.bootstrapStream.streamId);
  }

  console.log("Published drainage configuration to the isolated Forward node");
  const commands = async () => (await api("GET","/api/v1/control/commands?projectId="+projectId)).commands;
  const frames = async () => (await control("status")).commandFrames;
  const current = pointId => api("GET","/api/v1/realtime/points/latest?"+new URLSearchParams({projectId,nodeId,pointId}),undefined,[200,403,404]);
  async function update(pointId, value, after) {
    const [,ioa] = pointSpecs.find(([id])=>id===pointId);
    await control("update",{ioa,value});
    return until(()=>current(pointId),p=>p.availability==="current"&&p.point?.value.value===value
      &&(!after||nanos(p.point.receivedTime)>nanos(after)),`${pointId} = ${value}`);
  }
  async function repeatMotorContact(expected) {
    const before = await current("pump-feedback");
    assert.equal(before.availability,"current");
    assert.equal(before.point.value.value,expected);
    assert.equal((await control("repeat-pump-readback")).submitted,true);
    return until(()=>current("pump-feedback"),p=>p.availability==="current"&&p.point?.value.value===expected
      &&nanos(p.point.receivedTime)>nanos(before.point.receivedTime),"new independent reading of unchanged motor contact");
  }
  for (const [id] of pointSpecs) {
    const expected = (id==="pump-remote"&&!terminalEnabled&&interlock!=="local") || (id==="pump-maintenance"&&interlock==="maintenance")
      || (id==="pump-fault"&&interlock==="fault");
    await until(()=>current(id),p=>p.availability==="current"&&p.point?.value.value===expected,"initial "+id);
  }
  await update("well-high",false);
  await until(()=>api("GET","/api/v1/control/published-targets?projectId="+projectId),body=>
    body.capabilities?.automaticProtocolScenes && body.runtime.length===2
    && body.runtime.every(t=>blockedReason?!t.current&&t.reasonCode===blockedReason:t.current),"both pump targets reflect actual permissives");
  assert.deepEqual(await commands(),[]);
  assert.deepEqual(await frames(),[]);

  const context = {schemaVersion:1,result:"passed",environment:"loopback SCADA + Forward + simulated IEC104 device + disposable MySQL 8",
    initial:{highWater:false,pumpRunning:false,commands:0},projectId,revisionId,publicationId,triggerPoint:"well-high",
    triggerIoa:1008,pumpId:equipmentId,feedbackSource:"simulated motor after accepted IEC104 execute"};
  const save = evidence => fs.writeFileSync(evidencePath,JSON.stringify({...context,...evidence},null,2)+"\n",{flag:"wx",mode:0o600});
  if (waterProfile) {
    const terminalContext = {api,control,until,current,frames,commands,projectId,revisionId,profile:waterProfile};
    const feedbackSource = "independent running contact of simulated local motor";
    if (process.env.POWERCOMMSCADA_WELL_PUMP_MODE==="1") {
      const {exerciseWellPumpMode} = require("./well_pump_mode.cjs");
      save({feedbackSource,pumpMode:await exerciseWellPumpMode({...terminalContext,pumpFramePair})});
      return;
    }
    if (process.env.POWERCOMMSCADA_WELL_PUMP_FAULTS==="1") {
      const {exerciseWellPumpFaults} = require("./well_pump_faults.cjs");
      save({feedbackSource,pumpFaults:await exerciseWellPumpFaults(terminalContext)});
      return;
    }
    const reauthenticate = async () => {
      await until(async()=> {
        try { return (await request.get("/api/v1/health",{timeout:2000})).status(); }
        catch { return 0; }
      }, status=>status===200, "restarted isolated SCADA accepts requests",30000);
      const password = session.user.passwordChangeRequired ? loginPassword : bootstrapPassword;
      csrf = (await api("POST","/api/v1/auth/login",credentials(password))).csrfToken;
    };
    const {exerciseWellTerminal} = require("./well_terminal.cjs");
    const terminal = await exerciseWellTerminal({...terminalContext,reauthenticate});
    save({feedbackSource,terminal});
    return;
  }
  let levelRun;
  if (levelProfile) {
    const {exerciseWellLevelAlarms}=require("./well_level_alarms.cjs");
    levelRun=await exerciseWellLevelAlarms({api,control,until,current,frames,commands,profile:levelProfile,
      projectId,revisionId,floorId,areaId});
    // Complete a fresh scan from the pump device after the long sensor outage scenario.
    const contactIds=pointSpecs.map(([id])=>id).filter(id=>id!=="well-high");
    const before=await Promise.all(contactIds.map(current));
    assert.equal((await control("report-pump-contacts")).requested,true);
    for (const [index,id] of contactIds.entries()) {
      const prior=before[index].point;
      await until(()=>current(id),row=>row.availability==="current" && row.point?.quality.validity==="good"
        && row.point.value.value===prior.value.value && nanos(row.point.receivedTime)>nanos(prior.receivedTime),
        "fresh pump contact from IEC 104 device: "+id);
    }
    const low=await current("well-high");
    await update("well-high",false,low.point.receivedTime);
    await until(()=>api("GET","/api/v1/control/published-targets?projectId="+projectId),
      body=>body.capabilities?.automaticProtocolScenes && body.runtime.length===2 && body.runtime.every(t=>t.current),
      "original switch targets available after reconnect");
  }
  let firstStatsDay;
  function beijingDay(utcMillis) {
    return new Date(utcMillis+8*3600000).toISOString().slice(0,10);
  }
  async function takeStatistics(label,starts,stops,accept=()=>true) {
    const result = await until(async()=>{
      const days=[...new Set([firstStatsDay,beijingDay(Date.now())])];
      const daily=[];
      for (const date of days) {
        const query=new URLSearchParams({projectId,equipmentId,date});
        const day=await api("GET","/api/v1/equipment-statistics?"+query,undefined,[200,404]);
        if (!day.running) return null;
        assert.equal(day.projectId,projectId);assert.equal(day.equipmentId,equipmentId);
        assert.equal(day.revisionId,revisionId);assert.equal(day.feedbackPointId,"pump-feedback");
        assert.equal(day.date,date);assert.equal(day.timeZone,"Asia/Shanghai");
        for (const key of ["activations","deactivations","activeNanos","inactiveNanos","unknownNanos"])
          assert.match(day.running[key],/^(0|[1-9]\d*)$/);
        daily.push({date,runId:day.runId,resultVersion:day.resultVersion,evidenceThroughNanos:day.evidenceThroughNanos,running:day.running});
      }
      const sum=key=>daily.reduce((total,day)=>total+BigInt(day.running[key]),0n).toString();
      return {starts:sum("activations"),stops:sum("deactivations"),active:sum("activeNanos"),
        unknown:sum("unknownNanos"),daily};
    },s=>s&&s.starts===String(starts)&&s.stops===String(stops)&&accept(s),label,30000);
    statisticsEvidence[label]=result.daily;
    return result;
  }
  if (statisticsEnabled) {
    const baseline=await repeatMotorContact(false);
    firstStatsDay=beijingDay(Number(baseline.point.receivedTime.seconds)*1000);
    statisticsEvidence.baselineReadAt=baseline.point.receivedTime;
    await takeStatistics("stoppedBaseline",0,0,s=>s.daily.some(day=>day.evidenceThroughNanos
      &&BigInt(day.evidenceThroughNanos)>=nanos(baseline.point.receivedTime)));
  }
  if (interlock!=="none") {
    const trigger = await update("well-high",true);
    const query = new URLSearchParams({schemaVersion:"1",projectId,section:"audit",actorId:systemId,action:"control.request",
      outcome:"denied",requestId:"well-start",sourceId:"rules.automatic",reasonCode:blockedReason,limit:"10",
      fromUtc:new Date(Date.now()-60000).toISOString(),untilUtc:new Date(Date.now()+60000).toISOString()});
    const readAudit = async () => (await api("GET","/api/v1/iam/administration?"+query)).audit;
    const rows = await until(readAudit,items=>items.length>0,"automatic pump interlock denial in project audit");
    const record = rows[0];
    assert.equal(record.context.reasonCode,blockedReason);assert.equal(record.context.requestId,"well-start");
    assert.equal(record.actorId,systemId);assert.equal(record.outcome,"denied");
    await update("well-high",true,trigger.point.receivedTime);
    await delay(400);
    assert.equal((await readAudit()).length,1);
    assert.deepEqual(await commands(),[]);
    assert.deepEqual(await frames(),[]);
    save({interlock,reason:blockedReason,auditId:record.auditId,sceneId:record.context.requestId,actor:record.actorId,
      distinctCommands:0,deviceCommandFrames:0});
    console.log(`PASS: ${interlock} interlock, audited denial and no device frames`);
    return;
  }
  const results = [];
  let recoveryTrigger,repeatedRecovery;
  for (const high of [true,false]) {
    const action = high?"start":"stop", sceneId = "well-"+action;
    const trigger = !high&&recoveryTrigger ? recoveryTrigger : await update("well-high",high);
    const tracked = async () => (await commands()).find(c=>c.target.targetId==="pump-"+action);
    const pending = await until(tracked,c=>c?.reasonCode==="CONTROL_FEEDBACK_PENDING",`${action}: protocol confirmed, waiting for independent feedback`);
    assert.equal(pending.actor.subjectType,"system");
    assert.equal(pending.actor.actorId,systemId);
    assert.ok(pending.commandId.startsWith("s."+sceneId+"."));
    assert.deepEqual(pending.feedbackEvidence.sample,{});
    const oldFeedback = await current("pump-feedback");
    assert.equal(oldFeedback.point.value.value,!high);

    console.log(`Pump ${action}: protocol confirmed, independent feedback pending`);
    if (feedbackMode==="late"||feedbackMode==="missing") {
      const originalPath = "/api/v1/control/commands?"+new URLSearchParams({projectId,commandId:pending.commandId,includeFeedbackReview:"1"});
      const original = async () => {
        const {commands:rows}=await api("GET",originalPath);
        assert.equal(rows.length,1);assert.equal(rows[0].commandId,pending.commandId);
        return rows[0];
      };
      const unknown = await until(original,c=>c.status==="result_unknown","pump feedback times out");
      assert.equal(unknown.reasonCode,"CONTROL_FEEDBACK_TIMEOUT");
      assert.deepEqual(unknown.feedbackEvidence.sample,{});
      const checkReview = command => {
        const review = command.feedbackReview;
        assert.equal(review.state,"pending_review");assert.equal(review.commandId,pending.commandId);
        assert.equal(review.projectId,projectId);assert.equal(review.configRevision,revisionId);
        assert.equal(review.equipmentId,equipmentId);assert.equal(review.pointId,"pump-state");
        assert.equal(review.feedbackPointId,"pump-feedback");assert.equal(review.location.floorId,floorId);
        assert.equal(review.deadline,command.feedbackEvidence.deadline);
        assert.equal(review.historyReference.nodeId,nodeId);
        assert.equal(review.historyReference.bindingId,"pump-feedback-in");
        assert.equal(review.historyReference.sourceGeneration,"1");
        assert.equal(review.historyReference.streamId,command.feedbackEvidence.streamId);
        assert.equal(review.historyReference.sessionEpoch,command.executionGeneration);
        assert.equal(nanos({seconds:review.historyReference.fromSeconds,nanos:review.historyReference.fromNanos}),
          BigInt(Date.parse(review.deadline))*1000000n);
      };
      checkReview(unknown);
      if (statisticsEnabled) await takeStatistics("commandTimedOut",0,0);
      const initialWire = await frames();
      const wire = pumpFramePair(initialWire,true);
      if (feedbackMode==="late") {
        assert.equal((await control("deliver-pump-readback")).submitted,true);
      }
      const observed = await until(()=>current("pump-feedback"),
        p=>p.availability==="current" && p.point?.value.value===(feedbackMode==="late"),"independent motor contact after timeout");
      let lateSample;
      if (feedbackMode==="late") {
        assert.ok(nanos(observed.point.receivedTime)>=BigInt(Date.parse(unknown.feedbackEvidence.deadline))*1000000n);
        const ref = unknown.feedbackReview.historyReference;
        const window = new URLSearchParams({projectId,pointId:unknown.feedbackReview.feedbackPointId,fromSeconds:ref.fromSeconds,
          fromNanos:String(ref.fromNanos),throughSeconds:String(Number(observed.point.receivedTime.seconds)+1),
          throughNanos:"0",limit:"100"});
        const matches=s=>s.configRevision===revisionId&&s.nodeId===ref.nodeId&&s.streamId===ref.streamId&&s.sessionEpoch===ref.sessionEpoch
          &&s.point.bindingId===ref.bindingId&&s.point.sourceGeneration===ref.sourceGeneration&&s.point.value.value===true
          &&nanos(s.point.receivedTime)===nanos(observed.point.receivedTime);
        const page=await until(()=>api("GET","/api/v1/history/points?"+window),p=>p.samples.some(matches),
          "late independent pump observation for "+JSON.stringify({ref,received:observed.point.receivedTime}));
        const history=page.samples.find(matches);
        lateSample={pointId:history.point.pointId,received:history.point.receivedTime,sequence:history.sequence};
        if (statisticsEnabled) {
          await takeStatistics("lateRunningContact",1,0);
          statisticsEvidence.repeatedRunningAt=(await repeatMotorContact(true)).point.receivedTime;
          await takeStatistics("repeatedLateContact",1,0,s=>BigInt(s.active)>0n);
        }
      }
      const repeated = await update("well-high",true,trigger.point.receivedTime);
      await delay(400);
      const retained = await original();
      assert.equal(retained.status,unknown.status);
      assert.equal(retained.reasonCode,unknown.reasonCode);
      assert.equal(retained.requestSha256,pending.requestSha256);
      assert.deepEqual(retained.feedbackEvidence,unknown.feedbackEvidence);
      checkReview(retained);
      assert.deepEqual((await commands()).map(c=>c.commandId),[pending.commandId]);
      assert.deepEqual(await frames(),initialWire,"observing feedback or repeating high water must not send another frame");
      save({feedbackMode,distinctCommands:1,deviceCommandFrames:wire.length,
        commandId:pending.commandId,status:retained.status,reason:retained.reasonCode,wire,
        feedbackDeadline:retained.feedbackEvidence.deadline,protocolCompletedAt:retained.feedbackEvidence.protocolCompletedAt,
        commandFeedback:retained.feedbackEvidence.sample,feedbackReview:retained.feedbackReview,lateSample,
        ...(statisticsEnabled?{statistics:statisticsEvidence}:{}),observedFeedback:observed.point.value.value,
        observedFeedbackReceived:observed.point.receivedTime,repeatedHighWaterReceived:repeated.point.receivedTime});
      console.log(`PASS: ${feedbackMode} pump feedback, original command remains unknown, no retransmission`);
      return;
    }
    if (feedbackMode==="recovery") {
      if (high) {
        recoveryTrigger = await update("well-high",false);
        repeatedRecovery = await update("well-high",false,recoveryTrigger.point.receivedTime);
        assert.deepEqual((await commands()).map(c=>c.commandId),[pending.commandId]);
        pumpFramePair(await frames(),true);
      }
      assert.equal((await control("deliver-pump-readback")).submitted,true);
    }
    if (statisticsEnabled) {
      await takeStatistics(high?"startAwaitingContact":"stopAwaitingContact",high?0:1,0);
      assert.equal((await control("deliver-pump-readback")).submitted,true);
    }
    const completed = await until(tracked,c=>c?.reasonCode==="CONTROL_PROTOCOL_FEEDBACK_MATCHED",`${action}: awaiting new pump feedback`);
    assert.equal(completed.commandId,pending.commandId);
    assert.equal(completed.status,"protocol_completed");
    const feedback = completed.feedbackEvidence, sample = feedback.sample;
    assert.equal(completed.target.feedback.pointId,"pump-feedback");
    assert.equal(sample.value,high);
    const timeNs = (s,n) => BigInt(s)*1000000000n+BigInt(n);
    assert.ok(timeNs(sample.receivedSeconds,sample.receivedNanos)>timeNs(feedback.baselineSeconds,feedback.baselineNanos));
    const wire = await frames(), expectedFrames=2*(results.length+1);
    const pair = pumpFramePair(wire.slice(expectedFrames-2,expectedFrames),high);
    if (feedbackMode!=="recovery"||!high) {
      assert.equal(wire.length,expectedFrames);
      await update("well-high",high);
      await delay(400);
      assert.equal((await commands()).length,results.length+1);
      assert.equal((await frames()).length,expectedFrames,"unchanged level did not issue another pump command");
    }
    results.push({action,highWater:high,triggerReceived:trigger.point.receivedTime,commandId:completed.commandId,
      actor:systemId,sceneId,status:completed.status,reason:completed.reasonCode,wire:pair,
      independentFeedback:{pointId:"pump-feedback",ioa:1002,before:!high,after:sample.value,
        baseline:{seconds:feedback.baselineSeconds,nanos:feedback.baselineNanos},protocolCompletedAt:feedback.protocolCompletedAt,
        received:{seconds:sample.receivedSeconds,nanos:sample.receivedNanos},sequence:sample.sequence}});
    if (statisticsEnabled) {
      await takeStatistics(high?"confirmedStart":"confirmedStop",1,high?0:1);
      statisticsEvidence[high?"repeatedRunningAt":"repeatedStoppedAt"]=(await repeatMotorContact(high)).point.receivedTime;
      const before=await takeStatistics(high?"repeatedRunning":"repeatedStopped",1,high?0:1,s=>BigInt(s.active)>0n);
      if (high&&statisticsMode==="reconnect") {
        await control("forward-stop");
        await until(()=>current("pump-feedback"),p=>["stale","unavailable"].includes(p.availability),"pump readback unavailable offline");
        await control("forward-start");
        statisticsEvidence.reconnectedStream=await observationHead(statisticsEvidence.initialStream.streamId);
        await until(()=>current("pump-feedback"),p=>p.availability==="current"&&p.configRevision===revisionId
          &&p.point?.value.value===true,"running baseline after re-interrogation");
        statisticsEvidence.recoveredRunningAt=(await repeatMotorContact(true)).point.receivedTime;
        const liveHigh=await current("well-high");
        assert.equal(liveHigh.availability,"current");assert.equal(liveHigh.point.value.value,true);
        await update("well-high",true,liveHigh.point.receivedTime);
        await takeStatistics("afterDisconnection",1,0,s=>BigInt(s.unknown)>BigInt(before.unknown));
        assert.deepEqual((await commands()).map(c=>c.commandId),[completed.commandId]);
        assert.deepEqual(await frames(),wire);
      }
    }
  }
  assert.notEqual(results[0].commandId,results[1].commandId);
  if (statisticsMode==="cycle") {
    const userId="pump-stat-reader", temporary=randomBytes(24).toString("base64url"), password=randomBytes(24).toString("base64url");
    await iam({operation:"createUser",user:{userId,username:userId,displayName:"隔离统计读取员",enabled:true},password:temporary});
    async function assign(roleId,permissions) {
      await iam({operation:"createRole",role:{roleId,name:roleId,permissions,delegablePermissions:[],enabled:true}});
      await iam({operation:"createBinding",binding:{bindingId:roleId+"-binding",subjectType:"human_user",subjectId:userId,
        roleId,scopeType:"project",scopeId:projectId,validFrom:"",validUntil:"",enabled:true}});
    }
    await assign("pump-stat-catalog",["workspace.ops.enter","equipment.read","point.read"]);
    await assign("pump-stat-history",["workspace.ops.enter","history.read"]);
    const reader=await require("playwright").request.newContext({baseURL:origin,ignoreHTTPSErrors:true});
    async function login(secret) {
      const r=await reader.post("/api/v1/auth/login",{headers:{Origin:origin},data:{schemaVersion:"1",username:userId,password:secret}});
      assert.equal(r.status(),200);
      return r.json();
    }
    try {
      const firstLogin=await login(temporary);
      let secret=temporary;
      if (firstLogin.user.passwordChangeRequired) {
        const changed=await reader.post("/api/v1/auth/password",{headers:{Origin:origin,"X-CSRF-Token":firstLogin.csrfToken},
          data:{schemaVersion:"1",currentPassword:temporary,newPassword:password}});
        assert.equal(changed.status(),200,"change isolated reader's initial password");
        secret=password;await login(secret);
      }
      const url="/api/v1/equipment-statistics?"+new URLSearchParams({projectId,equipmentId,date:firstStatsDay});
      const denied=await reader.get(url);
      assert.equal(denied.status(),403);assert.equal(Object.hasOwn(await denied.json(),"running"),false);
      await assign("pump-stat-combined",["workspace.ops.enter","equipment.read","point.read","history.read"]);
      await login(secret);
      const allowed=await reader.get(url),body=await allowed.json();
      assert.equal(allowed.status(),200,"combined binding must authorize the pump day: "+(body.code||""));
      assert.ok(body.running);
      statisticsEvidence.authorization={splitBindings:denied.status(),combinedBinding:allowed.status()};
    } finally {await reader.dispose();}
  }
  const timing = statisticsEnabled?{statisticsMode,statistics:statisticsEvidence}:feedbackMode==="recovery"?{feedbackMode,firstLowWhileStarting:recoveryTrigger.point.receivedTime,
    repeatedLowWhileStarting:repeatedRecovery.point.receivedTime}:{simulatedMotorDelayMilliseconds:1200};
  if(levelRun) await levelRun.finishPumpCycle(results);
  save({...timing,...(levelRun?{levelAlarms:levelRun.evidence}:{}),distinctCommands:2,deviceCommandFrames:4,commands:results});
  console.log("PASS: one well, one pump, two automatically issued commands and two new independent readbacks");
}

module.exports = drainagePump;
