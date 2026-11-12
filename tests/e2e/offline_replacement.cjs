"use strict";
// Disposable real MySQL, SCADA, Forward and IEC 104 source. No user data.
const assert = require("node:assert/strict"), fs = require("node:fs"), net = require("node:net"), tls = require("node:tls"), crypto = require("node:crypto");
const {spawn} = require("node:child_process"), {setTimeout: delay} = require("node:timers/promises"), {request, chromium} = require("playwright");
if (!process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE?.startsWith("powercommscada_loop_") || process.env.POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION !== "1") throw Error("Disposable database required");
async function until(read, accept, label, timeout = 30000) {
  const deadline = Date.now() + timeout; let value;
  do { value = await read(); if (accept(value)) return value; await delay(200); } while (Date.now() < deadline);
  throw Error(`${label}: ${JSON.stringify(value)}`);
}
async function main() {
  let fixture, info, context, browser, logs = "", csrf = ""; const sockets = new Set();
  const password = crypto.randomBytes(24).toString("base64url"), nextPassword = crypto.randomBytes(24).toString("base64url");
  const proxy = tls.createServer(socket => {
    if (!info) return socket.destroy(); const upstream = net.connect(info.httpPort, "127.0.0.1");
    for (const stream of [socket, upstream]) { sockets.add(stream); stream.on("error", () => { socket.destroy(); upstream.destroy(); }); stream.on("close", () => sockets.delete(stream)); }
    socket.pipe(upstream).pipe(socket);
  });
  proxy.on("tlsClientError", () => {}); await new Promise(resolve => proxy.listen(0, "127.0.0.1", resolve));
  const origin = `https://127.0.0.1:${proxy.address().port}`;
  try {
    fixture = spawn(process.argv[2], [], {env:{...process.env, POWERCOMMSCADA_LOOP_ORIGIN:origin, POWERCOMMSCADA_LOOP_BOOTSTRAP_PASSWORD:password}, stdio:["ignore","pipe","pipe"]});
    fixture.stderr.on("data", data => { logs = (logs + data).slice(-24000); });
    info = await new Promise((resolve,reject) => { let output=""; const timer=setTimeout(() => reject(Error("fixture startup timeout")),180000); fixture.once("exit",code => {clearTimeout(timer);reject(Error(`fixture exited ${code}`));}); fixture.stdout.on("data",data => { output+=data; const end=output.indexOf("\n"); if(end>=0){clearTimeout(timer);resolve(JSON.parse(output.slice(0,end)));} }); });
    proxy.setSecureContext({key:fs.readFileSync(info.key), cert:fs.readFileSync(info.certificate)});
    context = await request.newContext({baseURL:origin, ignoreHTTPSErrors:true});
    const api = async (method, url, data, accepted=[200]) => {const response=await context.fetch(url,{method,data,headers:{Origin:origin,"X-CSRF-Token":csrf},timeout:30000});const body=await response.json();assert.ok(accepted.includes(response.status()),`${method} ${url} ${response.status()} ${JSON.stringify(body)}`);return body;};
    const control = async action => {const response=await fetch(`http://127.0.0.1:${info.controlPort}/control`,{method:"POST",headers:{"X-Test-Token":info.controlToken,"Content-Type":"application/json"},body:JSON.stringify({action})});assert.equal(response.status,200,action);return response.json();};
    await until(async()=>{try{return (await context.get("/api/v1/health")).status();}catch{return 0;}},status=>status===200,"SCADA ready");
    let login=await api("POST","/api/v1/auth/login",{schemaVersion:"1",username:"admin",password});csrf=login.csrfToken;
    if(login.user.passwordChangeRequired){await api("POST","/api/v1/auth/password",{schemaVersion:"1",currentPassword:password,newPassword:nextPassword});login=await api("POST","/api/v1/auth/login",{schemaVersion:"1",username:"admin",password:nextPassword});csrf=login.csrfToken;}
    await control("forward-start");
    const projectId="default-project", nodeId="loop-node", revisionId="offline-first", channelId="offline-channel", pointId="offline-point", bindingId="offline-binding";
    await api("POST","/api/v1/draft-revisions",{schemaVersion:"1",projectId,revisionId,expectedActiveRevisionId:null,expectedProjectRowVersion:"1",changeNote:"isolated offline replacement"},[201]);
    const settings={schemaVersion:1,configType:"iec104Client",remoteAddress:"127.0.0.1",port:info.devicePort,localAddress:"",commonAddress:1,stationTimeZone:"UTC",autoReconnect:true,reconnectIntervalMs:200,automaticGeneralInterrogation:true};
    await api("POST","/api/v1/draft-channels",{schemaVersion:"1",projectId,revisionId,channelId,nodeId,expectedRevisionRowVersion:"1",enabled:true,iec104Client:settings},[201]);
    await api("POST","/api/v1/draft-points",{schemaVersion:"1",projectId,revisionId,pointId,type:"single_point",name:"offline test",unit:"",expectedRevisionRowVersion:"2",iec104Inputs:[{bindingId,channelId,ioa:1001,typeId:1,enabled:true}],historyPolicy:null},[201]);
    const saveArtifact=async (revision,revisionVersion,artifactVersion)=>api("POST","/api/v1/draft-artifacts",{schemaVersion:"1",projectId,revisionId:revision,nodeId,expectedRevisionRowVersion:revisionVersion,expectedArtifactRowVersion:artifactVersion},[200,201]);
    await saveArtifact(revisionId,"3","0");
    const createTask=async(revision,publicationId,first=false)=>{const source=await api("GET",`/api/v1/publication-sources?${new URLSearchParams({projectId,revisionId:revision,nodeId})}`);return api("POST",first?"/api/v1/activation-tasks":"/api/v1/publication-tasks",{schemaVersion:"1",projectId,revisionId:revision,nodeId,publicationId,sourceRowVersion:source.sourceRowVersion,artifactRowVersion:source.artifactRowVersion,expectedActualRevision:source.expectedActualRevision},[201]);};
    const readTask=publicationId=>api("GET",`/api/v1/publication-tasks?${new URLSearchParams({projectId,publicationId})}`);
    const publish=async(revision,publicationId,first=false)=>{await createTask(revision,publicationId,first);await until(()=>api("POST","/api/v1/publication-tasks/dispatch",{schemaVersion:"1",projectId,nodeId,publicationId},[202,409]),v=>!v.code,"dispatch",30000);return until(()=>readTask(publicationId),v=>v.status==="completed"||v.status==="failed","publication",30000);};
    assert.equal((await publish(revisionId,"offline-initial",true)).status,"completed");
    const pointPath=`/api/v1/realtime/points/latest?${new URLSearchParams({projectId,nodeId,pointId})}`;
    await until(()=>control("status"),s=>s.clients===1,"old source connection"); await control("update");
    await until(()=>api("GET",pointPath,undefined,[200,404]),p=>p.availability==="current","old live value");
    const project=(await api("GET","/api/v1/projects?limit=50")).projects.find(p=>p.projectId===projectId);
    const nextRevision="offline-second";
    await api("POST","/api/v1/draft-revisions",{schemaVersion:"1",projectId,revisionId:nextRevision,expectedActiveRevisionId:revisionId,expectedProjectRowVersion:project.rowVersion,changeNote:"offline replacement"},[201]);
    const versions=await api("GET",`/api/v1/draft-artifacts?${new URLSearchParams({projectId,revisionId:nextRevision,nodeId})}`);
    await saveArtifact(nextRevision,versions.revisionRowVersion,versions.artifactRowVersion);
    await control("device-stop"); await control("forward-stop"); await control("forward-start");
    let result;
    if(process.env.POWERCOMMSCADA_TEST_CENTRAL_RUNTIME==='1'){
      await createTask(nextRevision,"offline-replacement");
      browser=await chromium.launch({headless:true,executablePath:process.env.POWERCOMMSCADA_TEST_BROWSER||'/usr/bin/google-chrome'});
      const browserContext=await browser.newContext({ignoreHTTPSErrors:true,storageState:await context.storageState()});
      const page=await browserContext.newPage();page.setDefaultTimeout(30000);
      await page.goto(origin+'/engineering');
      await until(async()=>{const button=page.locator('#engineering-nav-publication');if(await button.isVisible()&&await button.isEnabled()){await button.click();return true;}return false;},Boolean,'publication navigation',30000);
      const button=page.locator('#publication-flow-prepare');await until(async()=>await button.isVisible()&&await button.isEnabled(),Boolean,'pending task ready for review',30000);
      await button.click();
      try {await page.waitForURL('**/ops',{timeout:60000});await page.locator('#ops-tab-realtime[aria-selected="true"]').waitFor({timeout:30000});}
      catch(error){console.error('Browser publication diagnostic:',page.url(),(await page.locator('body').innerText()).slice(0,5000));throw error;}
      result=await readTask('offline-replacement');console.log('PASS real browser automatically opens central realtime after offline replacement');
    } else result=await publish(nextRevision,"offline-replacement");
    assert.equal(result.status,"completed",JSON.stringify(result));
    const stale=await api("GET",pointPath,undefined,[200,404]); assert.notEqual(stale.availability,"current");
    await control("device-start"); await until(()=>control("status"),s=>s.clients===1,"new source connection"); await control("update");
    await until(()=>api("GET",pointPath,undefined,[200,404]),p=>p.availability==="current"&&p.configRevision===nextRevision,"new revision live value",30000);
    console.log("PASS real IEC104 offline replacement, no false current value, source reconnect");
  } catch(error) { for(const key of ["forwardLog","scadaLog"])if(info?.[key]&&fs.existsSync(info[key]))console.error(`${key}\n${fs.readFileSync(info[key],"utf8").slice(-14000)}`);console.error(logs);throw error; }
  finally {await browser?.close();if(context)await context.dispose();if(info)try{await fetch(`http://127.0.0.1:${info.controlPort}/control`,{method:"POST",headers:{"X-Test-Token":info.controlToken,"Content-Type":"application/json"},body:JSON.stringify({action:"quit"})});}catch{}if(fixture){await delay(300);if(fixture.exitCode===null)fixture.kill("SIGTERM");}for(const socket of sockets)socket.destroy();await new Promise(resolve=>proxy.close(resolve));}
}
main().catch(error=>{console.error(error.stack);process.exitCode=1;});
