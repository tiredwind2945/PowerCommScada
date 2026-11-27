"use strict";

const assert = require("node:assert/strict");
const crypto = require("node:crypto");
const fs = require("node:fs");

// Run inside the managed MMS acceptance fixture, with an isolated MySQL and a
// real reporting endpoint. All configuration enters through the engineering API.
module.exports = async function exerciseSclAcquisition({api, until, control, port, iec104Port, freePort, scdPath}) {
  const projectId = "default-project", revisionId = "scl-generated", nodeId = "loop-node";
  const base = {schemaVersion:"1", projectId};
  const query = new URLSearchParams({projectId, revisionId});
  const engineering = (action, data) => api("POST", "/api/v1/engineering/" + action + "?projectId=" + projectId, {...base, ...data}, [200,201]);
  const setupState = () => api("GET", "/api/v1/engineering/setup?" + query);
  const versions = state => ({revisionId, expectedSetupRowVersion:state.setupRowVersion, expectedRevisionRowVersion:state.revisionRowVersion});
  await engineering("initialize", {revisionId, name:"SCL 采集验收", scheme:"central", operationId:"scl-init", expectedProjectRowVersion:"1"});
  const data = fs.readFileSync(scdPath);
  const sha256 = crypto.createHash("sha256").update(data).digest("hex");
  const identity = {sha256, fileId:"scl-" + sha256.slice(0,40), uploadId:"upload-acceptance"};
  const upload = await engineering("scl-upload", {...identity, totalBytes:data.length, offset:0, contentBase64:data.toString("base64")});
  assert.equal(upload.complete, true);
  const lookup = {...identity, revisionId, offset:0, report:"", ied:"", accessPoint:""};
  const directory = await engineering("scl-catalog", lookup);
  assert.deepEqual(directory.devices, [{ied:"IED1",accessPoint:"S1"}]);
  const device = directory.devices[0];
  const catalog = await engineering("scl-catalog", {...lookup,...device});
  const reference = "FUNCTIONAL_LD/LLN0$ST$Mod$stVal";
  const report = catalog.points.find(p=>p.key===reference).reports[0];
  const source = {channelId:"mms-channel", name:"试验装置", vendor:"", protocolId:"iec61850", nodeId,
    remoteAddress:"127.0.0.1", port, commonAddress:0, stationTimeZone:"UTC", equipmentCode:"", equipmentName:"",
    category:"general", stationCode:"site", stationName:"试验站", files:[], mms:{sha256,...device,reports:[report],points:[reference,"FUNCTIONAL_LD/LLN0$MX$AnIn$mag$f"]}};
  const csv="sourcePointId,name,type,ioa,typeId,unit\nswitch,开关状态,single_point,1001,1,\n";
  const legacy={...source,channelId:"existing-104",name:"104 装置",protocolId:"iec104",port:iec104Port,commonAddress:1,
    files:[{fileId:"existing-table",name:"points.csv",format:"csv",contentBase64:Buffer.from(csv).toString("base64"),
      sha256:crypto.createHash("sha256").update(csv).digest("hex"),sheetName:"",headerRow:1,mapping:{},defaults:{}}]};
  delete legacy.mms;
  await engineering("setup", {...versions(await setupState()), operationId:"scl-save",
    setup:{schemaVersion:1,projectId,scheme:"central",sources:[legacy,source],drawings:[],resolutions:{},
      sclOriginals:{[sha256]:{...identity,name:"device.scd",bytes:data.length}}}});
  const saved = await setupState();
  assert.equal(saved.setup.sclOriginals[sha256].packed, undefined);
  const restored = await engineering("scl-catalog", {...lookup,...device,uploadId:""});
  assert.deepEqual(restored.points,catalog.points);
  const plan = await engineering("plan", versions(saved));
  assert.equal(plan.ready,true,JSON.stringify(plan.issues));
  assert.equal(plan.pointCount,3);
  assert.equal(plan.channels.length,2);
  await engineering("generate", {...versions(saved), operationId:"scl-generate", planSha256:plan.planSha256,
    planToken:plan.planToken, planCreatedAtUtc:plan.planCreatedAtUtc});
  let state = await setupState();
  const forwardingSources=await api("GET","/api/v1/forwarding/sources?"+query+"&nodeId="+nodeId+"&limit=128");
  const legacyPoint=forwardingSources.points.find(p=>p.sources.some(s=>s.channelId==="existing-104"));
  assert.equal(legacyPoint.sources[0].ioa,1001);
  async function sendLegacySample() {
    await until(()=>control("status"),s=>s.clients>=1,"104 connected");
    await control("update",{device:1,ioa:1001,value:true});
  }
  const statusPoint=forwardingSources.points.find(p=>p.sources.some(s=>s.protocol==="iec61850")&&p.type!=="analog");
  await api("PUT","/api/v1/history/selection",{schemaVersion:1,projectId,revisionId,operationId:"select-mms-history",
    expectedRevisionRowVersion:state.revisionRowVersion,changes:[{pointId:statusPoint.pointId,historyPolicy:{schemaVersion:1,onValueChange:true,
      onQualityChange:true,periodicMillis:null,maximumGapMillis:null,floatDeadband:0,inputSource:"realtime"}}]});
  state=await setupState();
  const analog=forwardingSources.points.find(p=>p.type==="analog");
  assert.equal(analog.sourceStatus,"active");
  assert.equal(analog.sources[0].protocol,"iec61850");
  const outputPort=await freePort();
  const destination={destinationId:"mms-export",name:"MMS 上送",nodeId,enabled:true,protocol:"iec104Server",
    qualityLossPolicy:"allowWithDiagnostic",sendPolicy:{mode:"onChange",deadband:0,intervalMs:1000,durable:false},
    iec104Server:{listenAddress:"127.0.0.1",port:outputPort,commonAddress:1,maximumConnections:4,independentSessions:true,interrogationEnabled:true,clockSynchronizationEnabled:false,stationTimeZone:"UTC"}};
  const mapping={mappingId:"export-voltage",destinationId:destination.destinationId,sourcePointId:analog.pointId,
    expectedPointType:"analog",enabled:true,operation:"direct",scale:1,offset:0,iec104Address:{ioa:5001,typeId:13}};
  await api("PUT","/api/v1/forwarding/draft",{schemaVersion:1,projectId,revisionId,operationId:"mms-forward",
    expectedRevisionRowVersion:state.revisionRowVersion,expectedConfigurationRowVersion:"0",
    configuration:{schemaVersion:2,projectId,destinations:[destination],mappings:[mapping],iec104Ranges:[]}});
  state=await setupState();
  const bundle = process.env.POWERCOMMSCADA_MMS_BUNDLE === "1";
  const format = bundle ? {artifactFormat:"bundle_v1"} : {};
  let artifact = await api("POST","/api/v1/draft-artifacts",{...base,...format,revisionId,nodeId,expectedRevisionRowVersion:state.revisionRowVersion,expectedArtifactRowVersion:"0"},[200,201]);
  const rule={schemaVersion:3,projectId,configRevision:revisionId,nodeId,ruleId:"generated-position",ruleVersion:"v1",
    pointId:statusPoint.pointId,bindingId:statusPoint.sources[0].bindingId,channelId:source.channelId,
    kind:statusPoint.type==="double_point"?"doublePointEquals":"booleanEquals",doublePointValue:"on",booleanValue:true,
    threshold:0,hysteresis:0,activationDelayMillis:0,recoveryDelayMillis:0,severity:"warning",guidance:"核对位置"};
  const savedRule=await api("PUT","/api/v1/alarms/draft",{schemaVersion:1,projectId,revisionId,
    expectedRevisionRowVersion:state.revisionRowVersion,expectedRuleRowVersion:"0",enabled:true,rule});
  artifact=await api("POST","/api/v1/draft-artifacts",{...base,...format,revisionId,nodeId,expectedRevisionRowVersion:savedRule.revisionRowVersion,
    expectedArtifactRowVersion:artifact.artifactRowVersion},[200,201]);
  if (bundle) {
    const endpoint = "/api/v1/publication-batches", batchId = "scl-mixed-batch";
    const versions = await api("GET",endpoint+"/sources?"+query);
    assert.equal(versions.nodes[0].artifactFormat,"bundle_v1");
    const common = {schemaVersion:1,projectId,batchId};
    const created = await api("POST",endpoint,{...common,operationId:"create-mms-batch",revisionId,
      expectedProjectRowVersion:versions.projectRowVersion,expectedRevisionRowVersion:versions.revisionRowVersion,
      nodes:[{nodeId,artifactRowVersion:artifact.artifactRowVersion}]},[200,201]);
    await until(()=>api("GET","/api/v1/publication-sources?"+query+"&nodeId="+nodeId),
      result=>result.nodeOnline===true,"MMS bundle node admitted before dispatch",45000);
    const dispatch=await api("POST",endpoint+"/dispatch",{...common,operationId:"dispatch-mms-batch",expectedBatchRowVersion:created.rowVersion},[200,202,503]);
    if (dispatch.code) assert.equal(dispatch.code,"SCOPE_RESULT_UNKNOWN");
    // A partition becomes current only after every declared input has a value.
    await sendLegacySample();
    await until(()=>api("GET",endpoint+"?"+new URLSearchParams({projectId,batchId}),undefined,[200,403,503]),
      result=>result.status==="ready" && result.runtimeReady,"mixed bundle ready",35000);
  } else {
    const publicationId="generated-mms-publication";
    const sourceVersion=await api("GET","/api/v1/publication-sources?"+query+"&nodeId="+nodeId);
    assert.equal(sourceVersion.artifactRowVersion,artifact.artifactRowVersion);
    await api("POST","/api/v1/activation-tasks",{...base,revisionId,nodeId,publicationId,sourceRowVersion:sourceVersion.sourceRowVersion,
      artifactRowVersion:artifact.artifactRowVersion,expectedActualRevision:sourceVersion.expectedActualRevision},[201]);
    await until(()=>api("POST","/api/v1/publication-tasks/dispatch",{...base,nodeId,publicationId},[202,409]),p=>!p.code,"SCL dispatch");
    await until(()=>api("GET","/api/v1/publication-tasks?projectId="+projectId+"&publicationId="+publicationId),p=>p.status==="completed","SCL publication");
  }
  const pointId="mms-"+crypto.createHash("sha256").update(JSON.stringify(["mms-channel",device.ied,device.accessPoint,...reference.split("/")])).digest("hex").slice(0,40);
  if (!bundle) await sendLegacySample();
  await until(()=>api("GET","/api/v1/realtime/points/latest?"+new URLSearchParams({projectId,nodeId,pointId:legacyPoint.pointId}),undefined,[200,403,404]),
    p=>p.availability==="current" && p.point?.value?.value===true,"same node IEC104 current");
  const realtime=await until(()=>api("GET","/api/v1/realtime/points/latest?projectId="+projectId+"&nodeId="+nodeId+"&pointId="+pointId,undefined,[200,403,404]),p=>p.availability==="current","generated MMS current");
  assert.equal(realtime.point.quality.raw.protocol,"iec61850");
  assert.ok(realtime.point.sourceTime);
  if(process.env.POWERCOMMSCADA_MMS_DBPOS==="1"){
    const values=new Set();
    await until(async()=>{
      const sample=await api("GET","/api/v1/realtime/points/latest?projectId="+projectId+"&nodeId="+nodeId+"&pointId="+pointId);
      assert.equal(sample.point.value.kind,"doublePoint");
      values.add(sample.point.value.value);return values.size;
    },size=>size===4,"all four Dbpos states");
    assert.deepEqual([...values].sort(),["indeterminate","intermediate","off","on"]);
  }
  await until(()=>api("GET","/api/v1/alarms/events?projectId="+projectId+"&ruleId=generated-position&afterOrdinal=0&limit=100"),
    response=>["activated","recovered"].every(kind=>response.events.some(e=>e.transition.kind===kind&&e.transition.point.quality.raw.protocol==="iec61850")),"generated MMS alarm transitions");
  await until(()=>api("GET","/api/v1/history/points?"+new URLSearchParams({projectId,pointId,fromSeconds:String(Math.floor(Date.now()/1000)-600),fromNanos:"0",
    throughSeconds:String(Math.floor(Date.now()/1000)+1),throughNanos:"0",limit:"100"}),undefined,[200,403,404]),
    response=>response.samples?.some(s=>s.point.quality?.raw?.protocol==="iec61850"&&s.point.sourceTime),"generated MMS history");
  const path=require("node:path"), receiverDir=fs.mkdtempSync(path.join(require("node:os").tmpdir(),"scl-104-receiver-"));
  const receiver=require("node:child_process").spawn(path.resolve(path.dirname(process.argv[2]),"../simulators/powercomm-104-receiver"),
    ["--port",String(outputPort),"--state-dir",receiverDir],{stdio:"ignore"});
  const exit=new Promise((resolve,reject)=>{receiver.once("error",reject);receiver.once("exit",resolve);});
  try{
    await until(async()=>{
      const file=path.join(receiverDir,"samples.jsonl");if(!fs.existsSync(file))return [];
      return fs.readFileSync(file,"utf8").trim().split("\n").filter(Boolean).map(row=>JSON.parse(row));
    },rows=>rows.some(row=>row.ioa===5001&&Number.isFinite(row.value)),"MMS value received over IEC104");
  } finally {receiver.kill("SIGTERM");await exit;fs.rmSync(receiverDir,{recursive:true,force:true});}

  await until(()=>control("event-status"),s=>s.persisted>=2&&s.persisted===s.unique,"generated MMS SOE");
  console.log("PASS SCL upload, saved catalog, selection, generation, publication, MMS current with quality/source time, durable SOE, alarm, history and IEC104 receiver");
};
