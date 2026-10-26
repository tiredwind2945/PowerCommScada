"use strict";
// Opt-in capacity scene: shipped APIs/UI and independent product processes.
// The only DOM instrumentation observes rendered text; it changes no app state.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const {execFile: execFileCallback} = require("node:child_process");
const execFile = require("node:util").promisify(execFileCallback);
const {setTimeout: delay} = require("node:timers/promises");

exports.run = async function run({page,context,origin,login,createdPoint,clickApi,
  showPublication,readPublication,readPoint,status,control,until,openDetails,enterRestoredWorkspace,timings=()=>[]}) {
  const points=Number(process.env.POWERCOMMSCADA_LOOP_RTDB_POINTS);
  const seconds=Number(process.env.POWERCOMMSCADA_LOOP_RTDB_SECONDS);
  const filename=process.env.POWERCOMMSCADA_LOOP_RTDB_EVIDENCE;
  assert.ok([1000,4096].includes(points) && Number.isInteger(seconds) && seconds>=1 && seconds<=1800);
  assert.ok(filename && !fs.existsSync(filename), "use a fresh evidence path");
  const evidence={schemaVersion:1,scope:"auxiliary-real-chain",complete:false,points,seconds,
    rate:points,startedAt:new Date().toISOString(),windows:[],
    sessionActivity:{method:"GET /api/v1/auth/me",intervalSeconds:60,requests:0},
    path:"IEC104 simulator -> independent Forward -> v1 TLS -> SCADA RTDB -> authenticated HTTP/WS -> shipped browser",
    historyCoverage:"loop-point only; other test points have no history policy"};
  const save=()=>{fs.mkdirSync(path.dirname(filename),{recursive:true});fs.writeFileSync(filename,JSON.stringify(evidence,null,2)+"\n");};
  const id=i=>i===0?"loop-point":`capacity-${String(i).padStart(4,"0")}`;
  const ownedSql=async query=>{
    const socket=process.env.POWERCOMMSCADA_TEST_ADMIN_MYSQL_SOCKET;assert.ok(socket);
    const result=await execFile(process.env.POWERCOMMSCADA_LOOP_MYSQL_CLIENT||"mysql",["--no-defaults",`--socket=${socket}`,"-uroot",
      `--database=${process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE}`,"--batch","--skip-column-names","--execute",query],
      {timeout:3000,maxBuffer:16384,env:{...process.env,MYSQL_PWD:process.env.POWERCOMMSCADA_TEST_ADMIN_MYSQL_PASSWORD||""}});
    return result.stdout.trim();
  };
  const databaseMetrics=async()=>{
    const database=process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE;assert.match(database,/^[A-Za-z0-9_]+$/);
    return ownedSql("SELECT 'settings',@@GLOBAL.innodb_flush_log_at_trx_commit,@@GLOBAL.sync_binlog,@@GLOBAL.innodb_buffer_pool_size,@@GLOBAL.innodb_redo_log_capacity,@@GLOBAL.innodb_io_capacity,@@GLOBAL.innodb_io_capacity_max,@@GLOBAL.innodb_max_dirty_pages_pct_lwm,@@GLOBAL.innodb_max_dirty_pages_pct,@@GLOBAL.innodb_flushing_avg_loops,@@GLOBAL.innodb_flush_method,@@GLOBAL.innodb_use_fdatasync;"
      +"SHOW GLOBAL STATUS WHERE Variable_name IN ('Innodb_buffer_pool_pages_dirty','Innodb_buffer_pool_pages_total','Innodb_buffer_pool_wait_free','Innodb_buffer_pool_pages_flushed','Innodb_buffer_pool_reads','Innodb_log_waits','Innodb_os_log_written','Innodb_os_log_fsyncs','Innodb_data_fsyncs','Innodb_data_written','Innodb_pages_written','Innodb_data_pending_fsyncs','Innodb_data_pending_writes','Innodb_redo_log_checkpoint_lsn','Innodb_redo_log_current_lsn');"
      +`SELECT 'commit_us',COUNT_STAR,ROUND(SUM_TIMER_WAIT/1000000),ROUND(MAX_TIMER_WAIT/1000000) FROM performance_schema.events_statements_summary_by_digest WHERE SCHEMA_NAME='${database}' AND DIGEST_TEXT='COMMIT';`);
  };
  try {
    const listed=await context.request.get(`${origin}/api/v1/draft-points/list?projectId=default-project&revisionId=loop-revision`);
    assert.equal(listed.status(),200);
    let revision=BigInt((await listed.json()).revisionRowVersion);
    for(let i=1;i<points;++i){
      const response=await context.request.post(`${origin}/api/v1/draft-points`,{
        headers:{Origin:origin,"X-CSRF-Token":login.csrfToken},data:{
          schemaVersion:"1",projectId:"default-project",revisionId:"loop-revision",pointId:id(i),
          type:createdPoint.type,name:`容量点${i}`,unit:"",expectedRevisionRowVersion:String(revision),
          historyPolicy:null,iec104Inputs:[{...createdPoint.iec104Inputs[0],bindingId:`capacity-binding-${i}`,ioa:1001+i}]}});
      assert.equal(response.status(),201,`create point ${i}: ${await response.text()}`);
      ++revision;
      if(i%512===0)console.log(`RTDB scene: configured ${i}/${points}`);
    }
    // Seed the device, then stop it before publication/snapshot proof.
    await control("capacity-start",{seconds:2});
    await until(()=>control("capacity-status"),v=>!v.running&&v.pending===0,"device seed",10000);
    await delay(1000);
    await page.reload();
    await showPublication();
    await page.locator("#publication-create-id").fill("capacity-publication");
    await page.locator("#publication-create-revision").fill("loop-revision");
    await page.locator("#publication-create-node").fill("loop-node");
    await clickApi("#draft-prepare-check","/api/v1/draft-artifacts","GET");
    await clickApi("#draft-prepare-save","/api/v1/draft-artifacts","POST",[200,201]);
    await clickApi("#publication-source-button","/api/v1/publication-sources","GET");
    await clickApi("#publication-create-button","/api/v1/activation-tasks","POST",[201]);
    await clickApi("#publication-dispatch-button","/api/v1/publication-tasks/dispatch","POST",[202]);
    await until(()=>readPublication("capacity-publication"),v=>v==="completed","capacity publication",60000);
    await until(status,v=>v.clients===1,"one collector");
    await until(()=>readPoint(id(points-1)),v=>v.availability==="current","complete point snapshot",30000);
    const installed=await readPoint();
    let synchronizedPoint=installed;
    const startupStreams=new Set([installed.streamId]);
    // RTDB installation precedes the durable initial-boundary ACK. Start the
    // load only after that independent recovery path has completed its prefix.
    const boundary=await until(async()=>{
      const point=await readPoint();
      if(point.availability!=="current")return null;
      startupStreams.add(point.streamId);
      const response=await context.request.get(`${origin}/api/v1/alarms/observation-recovery/boundaries?projectId=default-project&nodeId=loop-node`);
      if(response.status()!==200)return null;
      // Public rows omit pointStreamId. Correlate their opaque ID through this
      // runner's private disposable SQL socket; all counter reads still use the
      // authorized product API. No application state or source data is changed.
      assert.match(point.streamId,/^[0-9a-f-]{36}$/);assert.match(point.sessionEpoch,/^[1-9][0-9]{0,19}$/);
      const query="SELECT boundary_id FROM recovery_observation_boundaries WHERE project_id='default-project' AND node_id='loop-node'"
        +` AND JSON_UNQUOTE(JSON_EXTRACT(CONVERT(boundary_json USING utf8mb4),'$.pointStreamId'))='${point.streamId}'`
        +` AND JSON_UNQUOTE(JSON_EXTRACT(CONVERT(boundary_json USING utf8mb4),'$.sessionEpoch'))='${point.sessionEpoch}' LIMIT 1`;
      const boundaryId=await ownedSql(query);
      const row=(await response.json()).boundaries.find(item=>item.boundaryId===boundaryId
        &&item.configRevision==="loop-revision"&&item.rawPrefixPersisted===true&&item.captureClosed===false);
      if(!row)return null;
      await delay(250);const confirmed=await readPoint();
      if(confirmed.availability!=="current"||confirmed.streamId!==point.streamId)return null;
      synchronizedPoint=confirmed;return row;
    },Boolean,"initial original-observation boundary persisted",30000);
    evidence.initialBoundary={boundaryId:boundary.boundaryId,rawStreamId:boundary.streamId,
      nextSequence:boundary.nextSequence,rawPrefixPersisted:boundary.rawPrefixPersisted};
    evidence.startup={observedStreamCount:startupStreams.size,sessionEpoch:synchronizedPoint.sessionEpoch};
    const readRawBoundary=async()=>{
      const response=await context.request.get(`${origin}/api/v1/alarms/observation-recovery/boundaries?projectId=default-project&nodeId=loop-node`);
      assert.equal(response.status(),200,"original-observation boundary remains readable");
      const row=(await response.json()).boundaries.find(item=>item.boundaryId===boundary.boundaryId);
      assert.ok(row&&row.streamId===boundary.streamId,"same original-observation stream");
      assert.equal(row.captureClosed,false,"original capture must stay active under normal load");
      return row;
    };
    await enterRestoredWorkspace("/ops");
    await openDetails("#ops-point-tools");
    await page.locator("#ops-project-id").fill("default-project");
    await page.locator("#ops-node-id").fill("loop-node");
    await page.locator("#ops-point-id").fill("loop-point");
    await page.locator("#ops-monitor-button").click();
    await until(()=>page.locator("#ops-availability").textContent(),v=>v==="当前","browser current");
    await delay(1000);
    // Point reads/subscriptions deliberately do not count as human activity.
    // Exercise the existing authenticated session activity API during this
    // active-client capacity scene, retaining the production idle policy.
    const activity=async()=>{
      const response=await context.request.get(`${origin}/api/v1/auth/me`);
      assert.equal(response.status(),200,"capacity client session activity");
      const session=await response.json();assert.equal(session.user.userId,login.user.userId);
      assert.equal(session.csrfToken,login.csrfToken);++evidence.sessionActivity.requests;
    };
    await activity();let nextActivityMs=60000;
    const before=await readPoint();
    assert.equal(before.availability,"current");
    assert.equal(before.streamId,synchronizedPoint.streamId,"matched initial boundary stays current before measurement");
    evidence.before={streamId:before.streamId,nextSequence:before.nextSequence};
    await page.evaluate(()=>{
      window.__rtdbEvidence={samples:[],last:"",overflow:false,negativeClockSamples:0};
      const element=document.querySelector("#ops-received-time");
      window.__rtdbEvidence.last=element.textContent;
      window.__rtdbEvidence.minimumReceivedMilliseconds=Date.now();
      const observer=new MutationObserver(()=>{
        const state=window.__rtdbEvidence,text=element.textContent;
        if(text===state.last)return;state.last=text;
        const match=/^(\d+)\.(\d{9}) Unix/.exec(text);
        if(!match)return;
        const received=Number(match[1])*1000+Number(match[2])/1e6;
        if(received<state.minimumReceivedMilliseconds)return; // pre-measurement display
        const lag=Date.now()-received;
        if(lag<0){++state.negativeClockSamples;return;}
        if(state.samples.length>=4096){state.overflow=true;return;}
        state.samples.push(lag);
      });
      observer.observe(element,{childList:true,characterData:true,subtree:true});
      window.__rtdbObserver=observer;
    });
    await control("capacity-start",{seconds});
    evidence.measurementStartedAt=new Date().toISOString();
    console.log(`RTDB scene: ${points} points x 1Hz for ${seconds}s`);
    for(;;){
      await delay(1000);
      const source=await control("capacity-status");
      if(source.elapsedMs>=nextActivityMs){await activity();nextActivityMs+=60000;}
      const current=await readPoint();
      assert.equal(current.availability,"current",JSON.stringify({availability:current.availability,code:current.code,message:current.message}));
      assert.equal(current.streamId,before.streamId,"stream must not resynchronize under normal load");
      evidence.lastSource=source;save();
      assert.equal(source.rejected,"0");assert.equal(source.errors,"0");
      if(process.env.POWERCOMMSCADA_LOOP_SQL_TIMING==="1"&&source.elapsedMs>=10000&&!evidence.databaseDiagnostics){
        const database=process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE;assert.match(database,/^[A-Za-z0-9_]+$/);
        evidence.databaseDiagnostics=await ownedSql("SELECT 'settings',@@GLOBAL.innodb_flush_log_at_trx_commit,@@GLOBAL.sync_binlog,@@GLOBAL.binlog_group_commit_sync_delay;"
          +`SELECT 'commit_us',COUNT_STAR,ROUND(AVG_TIMER_WAIT/1000000),ROUND(MAX_TIMER_WAIT/1000000) FROM performance_schema.events_statements_summary_by_digest WHERE SCHEMA_NAME='${database}' AND DIGEST_TEXT='COMMIT';`);
      }
      if(evidence.windows.length<Math.ceil(source.elapsedMs/5000)){
        const raw=await readRawBoundary();
        const render=await page.evaluate(()=>{
          const samples=window.__rtdbEvidence.samples.slice().sort((a,b)=>a-b);
          return {samples:samples.length,p95:samples[Math.max(0,Math.ceil(samples.length*.95)-1)]??null};
        });
        if(process.env.POWERCOMMSCADA_LOOP_SQL_TIMING==="1"){
          evidence.databaseSamples??=[];evidence.databaseSamples.push({elapsedMs:source.elapsedMs,metrics:await databaseMetrics()});
        }
        evidence.windows.push({elapsedMs:source.elapsedMs,offered:source.offered,completed:source.completed,
          centerApplied:String(BigInt(current.nextSequence)-BigInt(before.nextSequence)),
          rawReceivedNextSequence:raw.receivedNextSequence,rawCaptureClosed:raw.captureClosed,
          browserSamples:render.samples,browserObservedP95Milliseconds:render.p95});save();
      }
      if(!source.running&&source.pending===0){evidence.source=source;break;}
    }
    const offered=BigInt(points)*BigInt(seconds);
    const after=await until(readPoint,v=>v.availability==="current"&&v.streamId===before.streamId
      &&BigInt(v.nextSequence)-BigInt(before.nextSequence)===offered,"all source updates applied",20000);
    evidence.after={streamId:after.streamId,nextSequence:after.nextSequence};
    evidence.applied=String(BigInt(after.nextSequence)-BigInt(before.nextSequence));
    for(const key of ["offered","accepted","completed"])assert.equal(BigInt(evidence.source[key]),offered,key);
    const expectedRawNext=BigInt(boundary.nextSequence)+BigInt(after.nextSequence)-1n;
    const rawAfter=await until(readRawBoundary,row=>BigInt(row.receivedNextSequence)===expectedRawNext,
      "all original observations durably received",20000);
    evidence.originalObservations={frozenNextSequence:boundary.nextSequence,
      receivedNextSequence:rawAfter.receivedNextSequence,captureClosed:rawAfter.captureClosed,
      appliedDuringMeasurement:String(BigInt(rawAfter.receivedNextSequence)-BigInt(boundary.nextSequence)
        -(BigInt(before.nextSequence)-1n))};
    assert.equal(BigInt(evidence.originalObservations.appliedDuringMeasurement),offered);
    const samples=await page.evaluate(()=>{window.__rtdbObserver.disconnect();return window.__rtdbEvidence;});
    assert.equal(samples.overflow,false);
    assert.equal(samples.negativeClockSamples,0,"same-host timestamps must not move backwards");
    const latencies=[...samples.samples].sort((a,b)=>a-b);
    const missing=Math.max(0,seconds-latencies.length);
    // Missing render updates count as slow tail observations, not fast samples.
    const rank=Math.max(0,Math.ceil(Math.max(seconds,latencies.length)*.95)-1);
    const p95=latencies[rank]??Infinity;
    evidence.browser={samples:samples.samples.length,p95Milliseconds:p95,
      missingRenderUpdates:missing,negativeClockSamples:samples.negativeClockSamples,
      maximumMilliseconds:latencies.at(-1),latenciesMilliseconds:samples.samples,
      method:"Forward receive UTC -> DOM received-time mutation; same-host clock; missing updates count in slow tail"};
    assert.ok(p95<=1000,`browser p95=${p95}ms`);
    let checked=0;
    for(let from=0;from<points;from+=32){
      const references=Array.from({length:Math.min(32,points-from)},(_,j)=>({nodeId:"loop-node",pointId:id(from+j)}));
      const query=new URLSearchParams({projectId:"default-project",points:JSON.stringify(references)});
      const response=await context.request.get(`${origin}/api/v1/realtime/points/set?${query}`);
      assert.equal(response.status(),200);const result=await response.json();
      assert.equal(result.points.length,references.length);
      for(const point of result.points){assert.equal(point.availability,"current");
        assert.equal(point.state.point.value.value,Boolean((seconds-1)%2));++checked;}
    }
    evidence.pointsChecked=checked;
    const health=await context.request.get(`${origin}/api/v1/health`);
    evidence.health=await health.json();
    evidence.debugTimings=timings();evidence.complete=true;evidence.finishedAt=new Date().toISOString();save();
    console.log(`PASS: ${points} points; ${evidence.applied} applied; browser p95 ${p95}ms`);
  }catch(error){
    evidence.error=error.message;evidence.debugTimings=timings();evidence.finishedAt=new Date().toISOString();
    try{evidence.browserPartial=await page.evaluate(()=>window.__rtdbEvidence??null);}catch{}
    try{evidence.failureHealth=await (await context.request.get(`${origin}/api/v1/health`,{timeout:5000})).json();}catch{}
    if(process.env.POWERCOMMSCADA_LOOP_SQL_TIMING==="1")try{evidence.failureDatabase=await databaseMetrics();}catch{}
    save();throw error;
  }
};
