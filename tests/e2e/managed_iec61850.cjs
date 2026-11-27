"use strict";
const assert=require("node:assert/strict"),fs=require("node:fs"),net=require("node:net"),tls=require("node:tls"),crypto=require("node:crypto"),path=require("node:path");
const {spawn}=require("node:child_process"),{setTimeout:delay}=require("node:timers/promises");
const {request}=require("playwright");
if (!process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE?.startsWith("powercommscada_loop_") || process.env.POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION!=="1") {
 console.log("SKIP: disposable advanced MMS MySQL database not configured");process.exit(77);
}
async function until(read,accept,label,timeout=20000) {const end=Date.now()+timeout;let last;do {last=await read();if(accept(last))return last;await delay(150);}while(Date.now()<end);throw Error(`${label}: ${JSON.stringify(last)}`);}
async function freePort(){const s=net.createServer();await new Promise(r=>s.listen(0,"127.0.0.1",r));const p=s.address().port;await new Promise(r=>s.close(r));return p;}
async function line(child){return new Promise((resolve,reject)=>{let text="";const t=setTimeout(()=>reject(Error("fixture readiness timeout")),45000);child.once("exit",code=>{clearTimeout(t);reject(Error(`fixture exited ${code}`));});child.stdout.on("data",d=>{text+=d;const end=text.indexOf("\n");if(end>=0){clearTimeout(t);try{resolve(JSON.parse(text.slice(0,end)));}catch(e){reject(e);}}});});}
async function main(){let fixture,mms,context,info,csrf="",logs="";const sockets=new Set();
 const bootstrapPassword=crypto.randomBytes(24).toString("base64url"),loginPassword=crypto.randomBytes(24).toString("base64url");
 const integerSource=process.env.POWERCOMMSCADA_MMS_INTEGER==='1';
 const proxy=tls.createServer(socket=>{if(!info)return socket.destroy();const upstream=net.connect(info.httpPort,"127.0.0.1");for(const s of [socket,upstream]){sockets.add(s);s.on("error",()=>{socket.destroy();upstream.destroy();});s.on("close",()=>sockets.delete(s));}socket.pipe(upstream).pipe(socket);});proxy.on("tlsClientError",()=>{});
 await new Promise(r=>proxy.listen(0,"127.0.0.1",r));const origin=`https://127.0.0.1:${proxy.address().port}`;
 try {
  fixture=spawn(process.argv[2],[],{env:{...process.env,POWERCOMMSCADA_LOOP_ORIGIN:origin,POWERCOMMSCADA_LOOP_BOOTSTRAP_PASSWORD:bootstrapPassword},stdio:["ignore","pipe","pipe"]});fixture.stderr.on("data",d=>logs=(logs+d).slice(-18000));info=await line(fixture);
  proxy.setSecureContext({key:fs.readFileSync(info.key),cert:fs.readFileSync(info.certificate)});
  context=await request.newContext({baseURL:origin,ignoreHTTPSErrors:true});
  const responses=[];
  async function api(method,path,data,status=[200]){const r=await context.fetch(path,{method,data,headers:{Origin:origin,"X-CSRF-Token":csrf},timeout:30000});const body=await r.json();assert.ok(status.includes(r.status()),`${method} ${path} ${r.status()} ${JSON.stringify(body)}`);responses.push({method,path,status:r.status(),body});return body;}
  async function control(action,fields={}){const r=await fetch(`http://127.0.0.1:${info.controlPort}/control`,{method:"POST",headers:{"X-Test-Token":info.controlToken,"Content-Type":"application/json"},body:JSON.stringify({action,...fields})});assert.equal(r.status,200,`control ${action}`);return r.json();}
  await until(async()=>{try{return(await context.get('/api/v1/health')).status();}catch{return 0;}},s=>s===200,"SCADA ready");
  const firstLogin=await api("POST","/api/v1/auth/login",{schemaVersion:"1",username:"admin",password:bootstrapPassword});csrf=firstLogin.csrfToken;
  if (firstLogin.user.passwordChangeRequired) {
   assert.equal(firstLogin.availableWorkspaces.length,0);
   await api("POST","/api/v1/auth/password",{schemaVersion:"1",currentPassword:bootstrapPassword,newPassword:loginPassword});
   const login=await api("POST","/api/v1/auth/login",{schemaVersion:"1",username:"admin",password:loginPassword});csrf=login.csrfToken;
   assert.equal(login.user.passwordChangeRequired,false);
  }
  if (process.env.POWERCOMMSCADA_MMS_BUNDLE==="1") assert.equal((await control("mms-register")).registered,true);
  await control("forward-start");
  const port=await freePort();mms=spawn(process.argv[3],["--mode","source","--port",String(port),"--scd",process.argv[4],"--interval-ms","200",...(integerSource?["--integer-status"]:[]),...(process.env.POWERCOMMSCADA_MMS_DBPOS==="1"?["--double-status"]:[])],{stdio:["ignore","pipe","pipe"]});mms.stderr.on("data",d=>logs=(logs+d).slice(-18000));const mmsInfo=await line(mms);assert.equal(mmsInfo.event,"ready");
  if (process.env.POWERCOMMSCADA_MMS_ENGINEERING === "1") {
   await require("./scl_acquisition.cjs")({api,until,control,port,iec104Port:info.devicePort,freePort,scdPath:process.argv[4]});
   return;
  }
  const projectId="default-project",nodeId="loop-node",revisionId="mms-revision";
  await api("POST","/api/v1/draft-revisions",{schemaVersion:"1",projectId,revisionId,expectedActiveRevisionId:null,expectedProjectRowVersion:"1",changeNote:"IEC61850 real publication acceptance"},[201]);
  await api("POST","/api/v1/draft-channels",{schemaVersion:"1",projectId,revisionId,channelId:"mms-channel",nodeId,expectedRevisionRowVersion:"1",enabled:true,protocolId:"iec61850",iec104Client:null},[201]);
  await api("POST","/api/v1/draft-points",{schemaVersion:"1",projectId,revisionId,pointId:"mms-point",type:integerSource?"analog":"single_point",name:"MMS status",unit:"",expectedRevisionRowVersion:"2",inputProtocol:"iec61850",iec104Inputs:[],historyPolicy:{schemaVersion:1,onValueChange:true,onQualityChange:true,periodicMillis:null,maximumGapMillis:null,floatDeadband:0,inputSource:"events"}},[201]);
  const scd=fs.readFileSync(process.argv[4]),hash=crypto.createHash("sha256").update(scd).digest("hex");
  const model={schemaVersion:6,points:[{id:"mms-point",name:"MMS status",kind:integerSource?1:0,valueType:integerSource?1:0}],channels:[{id:"mms-channel",name:"MMS",protocol:1,role:0,enabled:true,config:{type:"iec61850-client",remoteAddress:"127.0.0.1",port,expectedIed:"IED1",defaultAccessPoint:"S1",scdResourceId:hash,autoReconnect:true,reconnectIntervalMs:100,subscriptions:[{id:"r1",domain:"FUNCTIONAL_LD",reportControlReference:"LLN0$RP$urcb",required:true,enableOnStart:true,generalInterrogationOnStart:true}]}}],bindings:[{id:"mms-binding",pointId:"mms-point",channelId:"mms-channel",mode:0,enabled:true,address:{type:"iec61850",ied:"IED1",accessPoint:"S1",domain:"FUNCTIONAL_LD",valueReference:"LLN0$ST$Mod$stVal",qualityReference:"LLN0$ST$Mod$q",timestampReference:"LLN0$ST$Mod$t",access:0}}],mappings:[],forwardRules:[],iec61850Resources:[{id:hash,sha256:hash,fileName:"iec61850_minimal.scd",contentBase64:scd.toString("base64")}]};
  const requestModel=value=>({schemaVersion:"1",projectId,revisionId,nodeId,expectedRevisionRowVersion:"3",expectedArtifactRowVersion:"0",runtimeModelBase64:Buffer.from(JSON.stringify(value,null,2)).toString("base64")});
  const corrupt=structuredClone(model);corrupt.iec61850Resources[0].contentBase64=Buffer.from("<bad/>").toString("base64");await api("POST","/api/v1/draft-artifacts",requestModel(corrupt),[400]);
  const wrong=structuredClone(model);wrong.channels[0].id="other-channel";wrong.bindings[0].channelId="other-channel";await api("POST","/api/v1/draft-artifacts",requestModel(wrong),[400]);
  const denied=await context.post('/api/v1/draft-artifacts',{headers:{Origin:origin},data:requestModel(model)});assert.equal(denied.status(),403);
  if(integerSource){const statusInteger=structuredClone(model);statusInteger.points[0].kind=0;await api("POST","/api/v1/draft-artifacts",requestModel(statusInteger),[400]);}
  const artifact=await api("POST","/api/v1/draft-artifacts",requestModel(model),[200,201]);assert.equal(artifact.sourceRowVersion,"3");
  const stale={...requestModel(model),expectedRevisionRowVersion:"2",expectedArtifactRowVersion:artifact.artifactRowVersion};await api("POST","/api/v1/draft-artifacts",stale,[409]);
  if(process.env.POWERCOMMSCADA_MMS_ALARMS==='1') {
   const rule={schemaVersion:3,projectId,configRevision:revisionId,nodeId,ruleId:'mms-alarm',ruleVersion:'v1',pointId:'mms-point',bindingId:'mms-binding',channelId:'mms-channel',kind:integerSource?'integerHigh':'booleanEquals',booleanValue:true,doublePointValue:'on',threshold:integerSource?9007199254740992:0,hysteresis:0,activationDelayMillis:0,recoveryDelayMillis:0,severity:'warning',guidance:'核对MMS状态'};
   const save=value=>({schemaVersion:1,projectId,revisionId,expectedRevisionRowVersion:'3',expectedRuleRowVersion:'0',enabled:true,rule:value});
   await api('PUT','/api/v1/alarms/draft',save({...rule,bindingId:'wrong'}),[400]);
   if(integerSource)await api('PUT','/api/v1/alarms/draft',save({...rule,kind:'analogHigh'}),[400]);
   await api('PUT','/api/v1/alarms/draft',save({...rule,schemaVersion:4,kind:'heartbeatTimeout',activationDelayMillis:1000}),[400]);
   const alarm=await api('PUT','/api/v1/alarms/draft',save(rule));assert.equal(alarm.revisionRowVersion,'4');
   // Saving the rule invalidates the old artifact; rebuild only after checking references.
   const changed=structuredClone(model);changed.bindings[0].id='changed-binding';
   const nextRequest=value=>({...requestModel(value),expectedRevisionRowVersion:'4',expectedArtifactRowVersion:artifact.artifactRowVersion});
   await api('POST','/api/v1/draft-artifacts',nextRequest(changed),[400]);
   if(integerSource){const retyped=structuredClone(model);retyped.points[0].valueType=2;await api('POST','/api/v1/draft-artifacts',nextRequest(retyped),[400]);}
   await api('POST','/api/v1/draft-artifacts',nextRequest(model),[200,201]);
   const pointEdit={schemaVersion:'1',projectId,revisionId,pointId:'mms-point',type:integerSource?'single_point':'analog',name:'MMS status',unit:'',expectedRevisionRowVersion:'4',expectedPointRowVersion:'1',iec104Inputs:[],historyPolicy:{schemaVersion:1,onValueChange:true,onQualityChange:true,periodicMillis:null,maximumGapMillis:null,floatDeadband:0,inputSource:'events'}};
   const pointDenied=await api('PUT','/api/v1/draft-points',pointEdit,[400]);assert.equal(pointDenied.code,'DRAFT_POINT_INVALID');
   const channelDenied=await api('PUT','/api/v1/draft-channels',{schemaVersion:'1',projectId,revisionId,channelId:'mms-channel',nodeId,expectedRevisionRowVersion:'4',expectedChannelRowVersion:'1',enabled:false,protocolId:'iec61850',iec104Client:null},[409]);assert.equal(channelDenied.code,'DRAFT_CHANNEL_CONFLICT');

  }
  const query=`projectId=${projectId}&revisionId=${revisionId}&nodeId=${nodeId}`;
  const source=await api("GET",`/api/v1/publication-sources?${query}`);const publicationId="mms-publication";
  await api("POST","/api/v1/activation-tasks",{schemaVersion:"1",projectId,revisionId,nodeId,publicationId,sourceRowVersion:source.sourceRowVersion,artifactRowVersion:source.artifactRowVersion,expectedActualRevision:source.expectedActualRevision},[201]);
  await until(()=>api("POST","/api/v1/publication-tasks/dispatch",{schemaVersion:"1",projectId,nodeId,publicationId},[202,409]),p=>p.status==="preparing" || !p.code,"MMS node admitted before dispatch",30000);
  await until(()=>api("GET",`/api/v1/publication-tasks?projectId=${projectId}&publicationId=${publicationId}`),p=>p.status==="completed","MMS publication committed",30000);
  const pointPath=`/api/v1/realtime/points/latest?projectId=${projectId}&nodeId=${nodeId}&pointId=mms-point`;
  const point=await until(async()=>{try{return await api("GET",pointPath,undefined,[200,404]);}catch{return null;}},p=>p?.availability==="current"&&p.point?.quality?.raw?.protocol==="iec61850","MMS point current",30000);
  assert.equal(point.configRevision,revisionId);assert.equal(point.point.value.kind,integerSource?"int64":"singlePoint");assert.ok(point.point.sourceTime);
  const before=await until(()=>control("event-status"),p=>p.persisted>=2&&p.persisted===p.unique&&p.queued===0,"MMS SOE locallyPersisted and drained",30000);assert.equal(before.first.quality.raw.protocol,"iec61850");assert.ok(before.first.sourceTime);assert.equal(before.first.effectiveConfigRevision,revisionId);assert.equal(before.first._sourceProtocol,undefined);
  if(process.env.POWERCOMMSCADA_MMS_ALARMS==='1') {
   const events=await until(()=>api('GET',`/api/v1/alarms/events?projectId=${projectId}&ruleId=mms-alarm&afterOrdinal=0&limit=100`),body=>body.events.some(item=>item.transition.kind==='activated')&&body.events.some(item=>item.transition.kind==='recovered'),'MMS live alarm activation and recovery',30000);
   for(const item of events.events){assert.equal(item.transition.point.quality.raw.protocol,'iec61850');assert.ok(item.transition.point.sourceTime);assert.equal(item.transition.point.bindingId,'mms-binding');
    if(integerSource){assert.equal(item.transition.point.value.kind,'int64');assert.equal(item.transition.point.value.value,item.transition.kind==='activated'?'9007199254740993':'9007199254740991');}}
  }
  const savedPath=path.join(path.dirname(info.forwardLog),"forward-data/applied.json");
  const saved=fs.readFileSync(savedPath);const savedModel=JSON.parse(Buffer.from(JSON.parse(saved).projectModelBase64,"base64"));
  assert.equal(savedModel.iec61850Resources[0].sha256,hash);assert.equal(savedModel.iec61850Resources[0].contentBase64,scd.toString("base64"));
  const projects=(await api("GET","/api/v1/projects?limit=50")).projects;
  const currentProject=projects.find(p=>p.projectId===projectId);assert.equal(currentProject.activeRevisionId,revisionId);
  const nextRevision="mms-revision-2";
  await api("POST","/api/v1/draft-revisions",{schemaVersion:"1",projectId,revisionId:nextRevision,expectedActiveRevisionId:revisionId,expectedProjectRowVersion:currentProject.rowVersion,changeNote:"SCL failure rollback and replacement"},[201]);
  const replacement=structuredClone(model),nextScd=Buffer.concat([scd,Buffer.from("\n<!-- revision 2 resource -->\n")]),nextHash=crypto.createHash("sha256").update(nextScd).digest("hex");
  replacement.channels[0].config.scdResourceId=nextHash;replacement.iec61850Resources=[{id:nextHash,sha256:nextHash,fileName:"revision2.scd",contentBase64:nextScd.toString("base64")}];
  const nextVersions=await api("GET",`/api/v1/draft-artifacts?projectId=${projectId}&revisionId=${nextRevision}&nodeId=${nodeId}`);
  await api("POST","/api/v1/draft-artifacts",{...requestModel(replacement),revisionId:nextRevision,expectedRevisionRowVersion:nextVersions.revisionRowVersion,expectedArtifactRowVersion:nextVersions.artifactRowVersion},[200,201]);
  const nextQuery=`projectId=${projectId}&revisionId=${nextRevision}&nodeId=${nodeId}`;
  async function replace(publicationId,blocked) {
   const source=await api("GET",`/api/v1/publication-sources?${nextQuery}`);
   await api("POST","/api/v1/publication-tasks",{schemaVersion:"1",projectId,revisionId:nextRevision,nodeId,publicationId,sourceRowVersion:source.sourceRowVersion,artifactRowVersion:source.artifactRowVersion,expectedActualRevision:source.expectedActualRevision},[201]);
   if(blocked)await control("snapshot-block");
   try {
    await until(()=>api("POST","/api/v1/publication-tasks/dispatch",{schemaVersion:"1",projectId,nodeId,publicationId},[202,409]),p=>!p.code,"replacement node admitted",30000);
    const task=await until(()=>api("GET",`/api/v1/publication-tasks?projectId=${projectId}&publicationId=${publicationId}`),p=>p.status===(blocked?"failed":"completed"),"MMS SCL replacement/rollback",30000);
    if(blocked)assert.equal(task.expectedActualRevision,revisionId);
   } finally {if(blocked)await control("snapshot-unblock");}
  }
  async function readReplacementPoint() {
   const point=await api("GET",pointPath,undefined,[200,403,404]);
   if(point.code && point.code==="SCOPE_CHANGED") return {};
   return point;
  }
  await replace("mms-failed-replacement",true);
  assert.deepEqual(fs.readFileSync(savedPath),saved,"failed replacement restores byte-identical saved SCL snapshot");
  await until(readReplacementPoint,p=>p.availability==="current"&&p.configRevision===revisionId,"old MMS runtime restored after resource commit failure",30000);
  await replace("mms-replacement",false);
  await until(readReplacementPoint,p=>p.availability==="current"&&p.configRevision===nextRevision,"replacement MMS resource applied",30000);
  const applied=JSON.parse(Buffer.from(JSON.parse(fs.readFileSync(savedPath)).projectModelBase64,"base64"));assert.equal(applied.iec61850Resources[0].sha256,nextHash);
  await control("scada-stop");await delay(1200);const isolated=await control("event-status");assert.ok(isolated.queued>0,"MMS SOE persisted during SCADA loss");
  await control("forward-stop");await control("forward-start");await delay(500);await control("scada-start");
  await until(()=>control("event-status"),p=>p.persisted>before.persisted&&p.persisted===p.unique&&p.queued===0,"MMS saved SCL restart/replay and checkpoint deletion",30000);
  await until(async()=>{try{return await api("GET",pointPath,undefined,[200,404]);}catch{return null;}},p=>p?.availability==="current"&&p.configRevision===nextRevision,"MMS point restored after both restarts",30000);
  assert.equal(JSON.parse(Buffer.from(JSON.parse(fs.readFileSync(savedPath)).projectModelBase64,"base64")).iec61850Resources[0].sha256,nextHash);
  const proof=process.env.POWERCOMMSCADA_MMS_RESPONSES;if(proof)fs.writeFileSync(proof,JSON.stringify(responses,null,2));
  if(process.env.POWERCOMMSCADA_MMS_PREVIEW_SECONDS) {
   const current=(await api("GET","/api/v1/projects?limit=50")).projects.find(p=>p.projectId===projectId);
   await api("POST","/api/v1/draft-revisions",{schemaVersion:"1",projectId,revisionId:"mms-review-draft",expectedActiveRevisionId:nextRevision,expectedProjectRowVersion:current.rowVersion,changeNote:"Disposable browser review draft"},[201]);
   fs.writeFileSync("/tmp/mms-managed-model.json",JSON.stringify(replacement,null,2));
   console.log(JSON.stringify({preview:origin,username:"admin",projectId,revisionId:"mms-review-draft",nodeId,file:"/tmp/mms-managed-model.json",httpPort:info.httpPort}));
   await delay(Math.min(600,Number(process.env.POWERCOMMSCADA_MMS_PREVIEW_SECONDS))*1000);
  }
  console.log(JSON.stringify({result:"PASS",path:"HTTP draft/model/SCL -> authorized publication -> authenticated TLS -> MMS current + MySQL raw SOE/locallyPersisted -> both restarts/replay",responses:responses.length,persistedBefore:before.persisted}));
 } catch(error) {
  for(const key of ["forwardLog","scadaLog"])if(info?.[key]&&fs.existsSync(info[key]))console.error(`${key}\n${fs.readFileSync(info[key],"utf8").slice(-24000)}`);
  console.error(logs);throw error;
 } finally {
  if(context)await context.dispose();if(info){try{await fetch(`http://127.0.0.1:${info.controlPort}/control`,{method:"POST",headers:{"X-Test-Token":info.controlToken,"Content-Type":"application/json"},body:JSON.stringify({action:"quit"})});}catch{}}
  if(mms)mms.kill("SIGTERM");if(fixture){await delay(300);if(fixture.exitCode===null)fixture.kill("SIGTERM");}
  for(const s of sockets)s.destroy();await new Promise(r=>proxy.close(r));if(logs&&process.exitCode)console.error(logs);
 }
}
main().catch(e=>{console.error(e.stack);process.exitCode=1;});
