'use strict';
// Disposable MySQL + shipped SCADA/Forward + 80 loopback IEC104 devices.
// All business changes use authenticated production APIs and the shipped UI.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),net=require('node:net'),tls=require('node:tls');
const {spawn}=require('node:child_process'),{createHash}=require('node:crypto'),{chromium}=require('playwright');
const delay=ms=>new Promise(r=>setTimeout(r,ms));
async function until(fn,label,ms=30000){const end=Date.now()+ms;let last;while(Date.now()<end){last=await fn();if(last)return last;await delay(200);}throw Error(`Timeout ${label}: ${JSON.stringify(last)}`);}
async function exit(p){if(!p||p.exitCode!==null||p.signalCode!==null)return;const stopped=()=>p.exitCode!==null||p.signalCode!==null;await Promise.race([new Promise(r=>p.once('exit',r)),delay(30000)]);if(!stopped()){p.kill('SIGTERM');await Promise.race([new Promise(r=>p.once('exit',r)),delay(15000)]);}if(!stopped()){p.kill('SIGKILL');await Promise.race([new Promise(r=>p.once('exit',r)),delay(5000)]);}if(!stopped())throw Error('fixture did not stop');}
async function port(){const s=net.createServer();await new Promise(r=>s.listen(0,'127.0.0.1',r));const n=s.address().port;await new Promise(r=>s.close(r));return n;}
(async()=>{
 assert.ok(process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE?.startsWith('powercommscada_loop_'));assert.equal(process.env.POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION,'1');
 const directory=path.resolve(process.env.POWERCOMMSCADA_PARTITION_HISTORY_EVIDENCE||'.build/partition-history-20261103/e2e');fs.mkdirSync(directory,{recursive:true});
 const joint=process.env.POWERCOMMSCADA_PARTITION_JOINT==='1';const enduranceSeconds=Number(process.env.POWERCOMMSCADA_PARTITION_SECONDS||0);assert.ok([0,120,7200].includes(enduranceSeconds));
  const centralSelected=process.env.POWERCOMMSCADA_CENTRAL_HISTORY_60==='1';
  const centralSoe=process.env.POWERCOMMSCADA_CENTRAL_SOE==='1';assert.ok(!centralSoe||(centralSelected&&!joint));
  const forward80=process.env.POWERCOMMSCADA_FORWARD_80==='1',forward80Output=process.env.POWERCOMMSCADA_FORWARD_80_OUTPUT==='1',pointCount=forward80||centralSelected?60000:100000,rowsPerSource=pointCount/80,scheme=forward80?'forward':'central';
  // The forwarding business is realtime only; even an explicit saved switch is
  // normalized off. The central 100000-point scene retains its history checks.
  const historyEnabled=!forward80;
  const expectedLivePoints=centralSelected?3000:joint?99920:pointCount;const outputEnabled=process.env.POWERCOMMSCADA_PARTITION_OUTPUT==='1';assert.ok(!centralSelected||!joint);assert.ok(!joint||!forward80Output);assert.ok(!forward80Output||outputEnabled,'forward80-output requires the partition output flag');
  const outputPoints=pointCount,outputSinglePoints=pointCount-80,outputAnalogPoints=80;
  let outputPort,receiverDir;
 const receiverStatus=()=>{try{return JSON.parse(fs.readFileSync(path.join(receiverDir,'status.json'),'utf8'));}catch{return null;}};
 let fixture,info,browser,page,receiver,progressTimer,fixtureErrors='';const sockets=new Set(),evidence={complete:false};
 const save=()=>fs.writeFileSync(path.join(directory,'result.json'),JSON.stringify(evidence,null,2));
 const proxy=tls.createServer(s=>{if(!info)return s.destroy();const u=net.connect(info.httpPort,'127.0.0.1');for(const x of [s,u]){sockets.add(x);x.on('error',()=>{s.destroy();u.destroy();});x.on('close',()=>sockets.delete(x));}s.pipe(u).pipe(s);});proxy.on('tlsClientError',()=>{});await new Promise(r=>proxy.listen(0,'127.0.0.1',r));const origin=`https://127.0.0.1:${proxy.address().port}`;
 const control=async(action,fields={})=>{const r=await fetch(`http://127.0.0.1:${info.controlPort}/control`,{method:'POST',headers:{'X-Test-Token':info.controlToken,'Content-Type':'application/json'},body:JSON.stringify({action,...fields}),signal:AbortSignal.timeout(180000)});assert.equal(r.status,200,action);return r.json();};
 try{
  fixture=spawn(process.argv[2],[],{env:{...process.env,POWERCOMMSCADA_LOOP_ORIGIN:origin,POWERCOMMSCADA_LOOP_FIXED_ADMIN:'1',POWERCOMMSCADA_LOOP_CENTRAL:'1',POWERCOMMSCADA_LOOP_PARTITION_BROWSER:'1',POWERCOMMSCADA_LOOP_PARTITION_HISTORY:'1',POWERCOMMSCADA_LOOP_DATA_BROWSER:'1',POWERCOMMSCADA_LOOP_LIFETIME_MS:String((enduranceSeconds+2400)*1000)},stdio:['ignore','pipe','pipe']});fixture.stderr.on('data',x=>fixtureErrors=(fixtureErrors+x).slice(-10000));
  info=await new Promise((resolve,reject)=>{let out='';const t=setTimeout(()=>reject(Error('fixture startup timeout')),180000);fixture.once('exit',c=>{clearTimeout(t);reject(Error(`fixture exit ${c}: ${fixtureErrors}`));});fixture.stdout.on('data',x=>{out+=x;const i=out.indexOf('\n');if(i>=0){clearTimeout(t);resolve(JSON.parse(out.slice(0,i)));}});});
  await until(async()=>{try{return (await fetch(`http://127.0.0.1:${info.httpPort}/api/v1/health`,{signal:AbortSignal.timeout(1000)})).ok;}catch{return false;}},'service health');
  proxy.setSecureContext({key:fs.readFileSync(info.key),cert:fs.readFileSync(info.certificate)});
  browser=await chromium.launch({headless:true,executablePath:process.env.POWERCOMMSCADA_TEST_BROWSER||'/usr/bin/google-chrome'});const context=await browser.newContext({ignoreHTTPSErrors:true,viewport:{width:1440,height:1000}});page=await context.newPage();page.setDefaultTimeout(15000);const errors=[];page.on('pageerror',e=>errors.push(e.message));page.on('response',async r=>{if(!/draft-artifacts|publication-batches|runtime\/catalog/.test(r.url()))return;try{(evidence.responses??=[]).push({url:r.url(),method:r.request().method(),status:r.status(),body:await r.json()});save();}catch{}});
  await page.goto(origin+'/login');if(await page.getByRole('radio',{name:'集控系统'}).isVisible())await page.getByRole('radio',{name:'集控系统'}).check();await page.locator('#password').fill('admin123');const logging=page.waitForResponse(r=>r.url().endsWith('/api/v1/auth/login')&&r.request().method()==='POST');await page.locator('#login-button').click();const logged=await logging;assert.equal(logged.status(),200);const login=await logged.json();await until(async()=>{const entry=page.locator('#workspace-list a[href="/engineering"]');if(await entry.isVisible())await entry.click();return page.url().endsWith('/engineering');},'authorized engineering entry');evidence.fixturePid=fixture.pid;evidence.fixtureLogs={scada:info.scadaLog,forward:info.forwardLog};evidence.fixedAdminLogin=true;console.log('PASS fixed admin login');
  progressTimer=setInterval(async()=>{try{evidence.progress=(await page.locator('body').innerText()).slice(-1800);save();}catch{}},30000);
  const headers={'Origin':origin,'X-CSRF-Token':login.csrfToken,'Content-Type':'application/json'};
  async function api(route,data,method='POST'){for(let attempt=0;attempt<4;attempt++){const r=await context.request.fetch(origin+route,{method,headers,timeout:240000,...(data?{data}:{})});const body=await r.json();if(method==='GET'&&route.startsWith('/api/v1/realtime/points/latest?')&&r.status()===404&&body.code==='POINT_NOT_FOUND')return {availability:'unavailable'};if(method==='GET'&&r.status()===503&&body.code==='AUTH_BUSY'&&body.retryable===true&&attempt<3){evidence.readBusyRetries=(evidence.readBusyRetries||0)+1;await delay(250);continue;}assert.ok(r.ok(),`${method} ${route}: ${r.status()} ${JSON.stringify(body)}`);return body;}}

  const projectId='default-project',revisionId='partition-history-draft',query=new URLSearchParams({projectId,revisionId});
  const started=Date.now();const setup=await control('partition-history-setup');assert.equal(setup.registered,true);assert.equal(setup.ports.length,80);
  if(joint){evidence.jointInventoryPreflight=await control('partition-joint-inventory');save();assert.equal(evidence.jointInventoryPreflight.ok,true,JSON.stringify(evidence.jointInventoryPreflight));}
   await api('/api/v1/engineering/initialize?projectId='+projectId,{schemaVersion:'1',projectId,revisionId,operationId:'history-initialize',expectedProjectRowVersion:'1',name:forward80?'80路六万点采集验收':'两站十万点默认历史验收',scheme});
  let state=await api('/api/v1/engineering/setup?'+query,null,'GET');
  const sources=setup.ports.map((port,channel)=>{
    let csv='sourcePointId,name,type,ioa,typeId,unit\n';
     for(let i=0;i<rowsPerSource;i++){const index=i*80+channel,analog=i===rowsPerSource-1;csv+=`source-${i},point-${String(index).padStart(6,'0')},${analog?'analog':'single_point'},${i+1},${analog?13:(joint||centralSoe)&&i===0?30:1},${analog?'kV':''}\n`;}
    return {channelId:`source-${channel}`,name:`装置${channel}`,vendor:'隔离模拟',protocolId:'iec104',nodeId:'loop-node',remoteAddress:'127.0.0.1',port,commonAddress:1,stationTimeZone:'UTC',equipmentCode:`device-${channel}`,equipmentName:`测控${channel}`,category:'general',stationCode:`station-${channel<40?1:2}`,stationName:`${channel<40?1:2}号站`,files:[{fileId:`file-${channel}`,name:`device-${channel}.csv`,format:'csv',contentBase64:Buffer.from(csv).toString('base64'),sha256:createHash('sha256').update(csv).digest('hex'),sheetName:'',headerRow:1,mapping:{},defaults:{}}]};
  });
   if(forward80)assert.notEqual(state.setup.historyRecordingEnabled,true,'new forward setup defaults to no history');
   await api('/api/v1/engineering/setup?projectId='+projectId,{schemaVersion:'1',projectId,revisionId,operationId:'history-save',expectedSetupRowVersion:state.setupRowVersion,expectedRevisionRowVersion:state.revisionRowVersion,setup:{schemaVersion:1,projectId,scheme,...(forward80?{historyRecordingEnabled:false}:{}),sources,drawings:[],resolutions:{}}});
   evidence.scope={scheme,pointCount,channels:80};console.log('PASS saved 80 CSV originals',pointCount);
  if(forward80){
    // The old staged UI was removed. Exercise the same authenticated staging
    // APIs before configuring the output, then publish through the current UI.
    state=await api('/api/v1/engineering/setup?'+query,null,'GET');
    const postTask=async(kind,action,fields)=>(await api(`/api/v1/engineering/${kind}/${action}?projectId=${projectId}`,{schemaVersion:'1',projectId,...fields})).task;
    let inspection=await postTask('inspection','start',{revisionId,taskId:'forward80-input-check',expectedSetupRowVersion:state.setupRowVersion,expectedRevisionRowVersion:state.revisionRowVersion});
    for(let count=0;inspection.state==='pending'&&count<162;count++)inspection=await postTask('inspection','step',{taskId:inspection.taskId,expectedTaskRowVersion:inspection.rowVersion});
    assert.equal(inspection.state,'completed');assert.equal(inspection.errorCount,0);assert.equal(inspection.rowCount,pointCount);
    let staged=await postTask('staging','start',{inspectionId:inspection.taskId,taskId:'forward80-staging'});
    for(let count=0;staged.state!=='completed'&&count<2000;count++)staged=await postTask('staging','step',{taskId:staged.taskId,expectedTaskRowVersion:staged.rowVersion});
    assert.equal(staged.state,'completed');assert.equal(staged.rowCount,pointCount);
    staged=await postTask('staging','review',{taskId:staged.taskId,expectedTaskRowVersion:staged.rowVersion});
    assert.equal(staged.reviewPlan.readyForGeneration,true);
    for(let count=0;staged.preparation?.state!=='completed'&&count<2000;count++)staged=await postTask('staging','prepare',{taskId:staged.taskId,expectedTaskRowVersion:staged.rowVersion});
    assert.equal(staged.preparation.state,'completed');assert.equal(staged.preparation.pointCount,pointCount);
    staged=await postTask('staging','verify',{taskId:staged.taskId,expectedTaskRowVersion:staged.rowVersion});
    staged=await postTask('staging','commit',{taskId:staged.taskId,expectedTaskRowVersion:staged.rowVersion});
    assert.ok(staged.commit);evidence.commitReceipt=staged;save();console.log('PASS authenticated 80-source input checks and staged commit');
  }else{
  await page.goto(origin+'/engineering');
  await page.getByRole('button',{name:'开始分批检查',exact:true}).click();await page.getByText('104输入检查已结束，请核对问题列表。',{exact:true}).waitFor({timeout:600000});
  console.log('PASS browser structure and IEC104 input checks');
  await page.getByRole('button',{name:'解析并暂存候选',exact:true}).click();
  await page.getByRole('button',{name:'核对并形成变更计划',exact:true}).click({timeout:600000});
  await page.getByRole('button',{name:'开始准备草稿',exact:true}).click({timeout:600000});
  await page.getByRole('button',{name:'核验整套准备',exact:true}).click({timeout:600000});
  await page.getByRole('button',{name:'提交工程草稿',exact:true}).waitFor({timeout:600000});
  console.log('PASS browser candidate review, plan, preparation and verification');
  let commits=0;
  await page.route('**/api/v1/engineering/staging/commit?*',async route=>{commits++;const response=await route.fetch({timeout:300000});evidence.commitReceipt=await response.json();save();if(response.status()!==200)return route.fulfill({response});await route.abort('failed');});
  await page.getByRole('button',{name:'提交工程草稿',exact:true}).click();await page.getByText(/请核查原暂存任务后继续/).waitFor({timeout:300000});
   await page.reload();if(forward80){
     await until(async()=>{if(await page.getByText(/原任务已提交工程草稿/).isVisible())return true;const section=page.getByRole('region',{name:'候选暂存与差异',exact:true});if((await section.innerText()).includes('认证服务繁忙')&&await section.getByRole('button',{name:'核查原暂存任务',exact:true}).isEnabled())await section.getByRole('button',{name:'核查原暂存任务',exact:true}).click();return false;},'original commit recovered after refresh',60000);
   }else await page.locator('.ps-preview-bar').waitFor();assert.equal(commits,1);await page.unroute('**/api/v1/engineering/staging/commit?*');
  }
   state=await api('/api/v1/engineering/setup?'+query,null,'GET');assert.equal(state.pointCount,pointCount);assert.equal(state.channelCount,80);evidence.importMs=Date.now()-started;
   let inventory=await control('partition-history-inventory');assert.equal(inventory.ok,true);assert.equal(inventory.draftPoints,pointCount);assert.equal(inventory.policies,forward80||centralSelected?0:pointCount);assert.equal(inventory.rows,0);
   let selectedIds=[];
   if(centralSelected){
     const initial=await api('/api/v1/history/selection?'+query,null,'GET');assert.equal(initial.selected.length,0);
     if(centralSoe){const list=await api('/api/v1/draft-points/list?'+new URLSearchParams({projectId,revisionId,limit:'100',text:'point-0000'}),null,'GET');
       const soe=list.points.filter(p=>p.type==='single_point'&&Number(p.name.slice(6))<80);assert.equal(soe.length,80);selectedIds.push(...soe.map(p=>p.pointId));}
     let after='';while(selectedIds.length<2920){const fields={projectId,revisionId,limit:'100'};if(after)fields.afterPointId=after;const list=await api('/api/v1/draft-points/list?'+new URLSearchParams(fields),null,'GET');
       for(const p of list.points)if(p.type==='single_point'&&selectedIds.length<2920&&!selectedIds.includes(p.pointId))selectedIds.push(p.pointId);
       after=list.nextAfterPointId;if(!after&&selectedIds.length<2920)throw Error('not enough draft state points');}
     const analogPage=await api('/api/v1/draft-points/list?'+new URLSearchParams({projectId,revisionId,limit:'100',text:'point-0599'}),null,'GET');
     const analogIds=analogPage.points.filter(p=>p.type==='analog').map(p=>p.pointId);assert.equal(analogIds.length,80);selectedIds.push(...analogIds);
     const policy={schemaVersion:1,onValueChange:true,onQualityChange:true,periodicMillis:null,maximumGapMillis:null,floatDeadband:0,inputSource:'realtime'};
     const operationId='history-select-3000';const selectionResponse=await context.request.put(origin+'/api/v1/history/selection',{headers,data:{schemaVersion:1,projectId,revisionId,operationId,expectedRevisionRowVersion:state.revisionRowVersion,changes:selectedIds.map(pointId=>({pointId,historyPolicy:analogIds.includes(pointId)?{...policy,onValueChange:false,periodicMillis:60000}:policy}))}});
     const selectionBody=await selectionResponse.json();
     if(selectionResponse.ok())evidence.selection=selectionBody;
     else if(selectionResponse.status()===503&&['SCOPE_RESULT_UNKNOWN','HISTORY_SELECTION_RESULT_UNKNOWN'].includes(selectionBody.code)){
       evidence.selectionUnknown=selectionBody;evidence.selection=await until(async()=>{const r=await context.request.get(origin+'/api/v1/engineering/operation?'+new URLSearchParams({projectId,operationId}),{headers});const b=await r.json();if([403,404,503].includes(r.status()))return false;assert.ok(r.ok(),JSON.stringify(b));return b;},'original selection operation receipt',60000);
       assert.equal(evidence.selection.action,'historySelect');assert.equal(evidence.selection.operationId,operationId);
     }else throw Error(`selection: ${selectionResponse.status()} ${JSON.stringify(selectionBody)}`);
     state=await api('/api/v1/engineering/setup?'+query,null,'GET');inventory=await control('partition-history-inventory');assert.equal(inventory.policies,3000);save();
   }
   evidence.beforePublication=inventory;save();
   console.log(forward80?'PASS authenticated staged commit without history':'PASS committed points with policies; lost response recovered',pointCount,evidence.importMs);
  if(joint) {
    const catalog=await api('/api/v1/forwarding/sources?'+new URLSearchParams({projectId,revisionId,q:'point-0000',limit:'100'}),null,'GET');
    let revision=state.revisionRowVersion;
    for(const row of catalog.points.filter(p=>Number(p.name.slice(6))<80)) {
      const point=await api('/api/v1/draft-points?'+new URLSearchParams({projectId,revisionId,pointId:row.pointId}),null,'GET');
      const saved=await api('/api/v1/draft-points',{schemaVersion:'1',projectId,revisionId,pointId:point.pointId,type:point.type,name:point.name,unit:point.unit,
        expectedRevisionRowVersion:revision,expectedPointRowVersion:point.rowVersion,iec104Inputs:point.iec104Inputs,
        historyPolicy:{...point.historyPolicy,inputSource:'events'}},'PUT');
      // Point responses carry the point CAS; reread the current draft version.
      revision=(await api('/api/v1/engineering/setup?'+query,null,'GET')).revisionRowVersion;
    }
    state=await api('/api/v1/engineering/setup?'+query,null,'GET');evidence.soePolicyPoints=80;
  }
  if(outputEnabled) {
    outputPort=await port();
    const destination={destinationId:'central-output',name:'十万点统一104出口',nodeId:'loop-node',enabled:true,protocol:'iec104Server',qualityLossPolicy:'allowWithDiagnostic',sendPolicy:{mode:'onChange',deadband:0,intervalMs:1000,durable:false},iec104Server:{listenAddress:'127.0.0.1',port:outputPort,commonAddress:1,maximumConnections:4,independentSessions:true,interrogationEnabled:true,clockSynchronizationEnabled:false,stationTimeZone:'UTC'}};
    const singleFirst=joint?2:1,singleLast=rowsPerSource-1,analogIoa=rowsPerSource;
    const iec104Ranges=sources.flatMap((source,channel)=>[
      {rangeId:`single-${channel}`,destinationId:'central-output',sourceChannelId:source.channelId,sourceTypeId:1,firstInputIoa:singleFirst,lastInputIoa:singleLast,firstOutputIoa:channel*rowsPerSource+singleFirst,outputTypeId:1,enabled:true},
      {rangeId:`analog-${channel}`,destinationId:'central-output',sourceChannelId:source.channelId,sourceTypeId:13,firstInputIoa:analogIoa,lastInputIoa:analogIoa,firstOutputIoa:channel*rowsPerSource+analogIoa,outputTypeId:13,enabled:true}]);
    if(joint)for(let channel=0;channel<80;channel++)iec104Ranges.push({rangeId:`soe-${channel}`,destinationId:'central-output',sourceChannelId:`source-${channel}`,sourceTypeId:30,firstInputIoa:1,lastInputIoa:1,firstOutputIoa:channel*rowsPerSource+1,outputTypeId:1,enabled:true});
    const began=Date.now();evidence.forwardingReceipt=await api('/api/v1/forwarding/draft',{schemaVersion:1,projectId,revisionId,operationId:'partition-output',expectedRevisionRowVersion:state.revisionRowVersion,expectedConfigurationRowVersion:'0',configuration:{schemaVersion:2,projectId,destinations:[destination],mappings:[],iec104Ranges}},'PUT');
    evidence.forwardingSaveMs=Date.now()-began;save();console.log('PASS saved',iec104Ranges.length,'bounded IEC104 ranges',evidence.forwardingSaveMs);
  }
  if(joint){
    let revision=evidence.forwardingReceipt.revisionRowVersion;
    const points=await api('/api/v1/forwarding/sources?'+new URLSearchParams({projectId,revisionId,q:'point-0000',limit:'100'}),null,'GET');
    evidence.alarmPoints=points.points.filter(p=>Number(p.name.slice(6))<80);assert.equal(evidence.alarmPoints.length,80);
    for(const p of evidence.alarmPoints){const source=p.sources[0],rule={schemaVersion:1,projectId,nodeId:'loop-node',ruleId:'alarm-'+p.name,ruleVersion:'v1',configRevision:revisionId,pointId:p.pointId,bindingId:source.bindingId,channelId:source.channelId,kind:'booleanEquals',booleanValue:true,doublePointValue:'on',threshold:0,hysteresis:0,activationDelayMillis:0,recoveryDelayMillis:0};
      const saved=await api('/api/v1/alarms/draft',{schemaVersion:1,projectId,revisionId,expectedRevisionRowVersion:revision,expectedRuleRowVersion:'0',enabled:true,rule},'PUT');revision=saved.revisionRowVersion;}
    evidence.alarmRevision=revision;save();console.log('PASS 80 independent zero-delay alarm rules');
  }
  await control('forward-start');await delay(2000);
   await page.goto(origin+'/engineering');
   let completedBatch=null;if(forward80)page.on('response',async response=>{if(!response.url().includes('/api/v1/publication-batches'))return;try{const body=await response.json();if(body.status==='ready'&&body.runtimeReady===true)completedBatch=body;}catch{}});
   const began=Date.now();if(forward80)await page.getByRole('button',{name:'检查与发布',exact:true}).click();else {await page.locator('#engineering-nav-publication').click();await page.locator('#publication-flow-prepare').click();}
  await until(async()=>{const ready=forward80?!!completedBatch:await page.locator('#partition-publication-status').getAttribute('data-ready').catch(()=>null)==='true';if(ready)return true;const message=await page.locator('body').innerText();if(/闭锁待核查|不接受|未启用|节点草稿模型无效/.test(message))throw Error(message);return false;},'default-history 80 partition publication',600000);
  if(forward80)await page.waitForURL('**/ops',{timeout:30000});
  evidence.readyMs=Date.now()-began;evidence.batchId=forward80?completedBatch.batchId:await page.locator('#partition-publication-id').innerText();
   evidence.gi=await control('partition-status');assert.deepEqual(evidence.gi,{gi:80,points:pointCount,failures:0});
  await page.screenshot({path:path.join(directory,'publication.png'),fullPage:true});
  inventory=await control('partition-history-inventory');assert.equal(inventory.rows,0,'GI snapshot must not manufacture historical events');evidence.afterSnapshot=inventory;
  console.log('PASS default-history publication and snapshot exclusion',evidence.readyMs);save();
  if(outputEnabled) {
    receiverDir=path.join(directory,'receiver');fs.mkdirSync(receiverDir,{recursive:true});
    receiver=spawn(path.resolve(path.dirname(process.argv[2]),'../simulators/powercomm-104-receiver'),['--port',String(outputPort),'--state-dir',receiverDir,'--points-per-channel',String(rowsPerSource),'--verify-partition-history'],{stdio:['ignore','ignore','pipe']});receiver.stderr.on('data',()=>{});
    evidence.outputGi=await until(()=>{const s=receiverStatus();return s?.capacityProfile?.unique===outputPoints&&s.capacityProfile.lastGiUnique===outputPoints&&s.capacityProfile.initial===outputPoints&&Number(s.generalInterrogationsCompleted)>0?s:false;},`unified IEC104 ${outputPoints} point GI`,180000);
    assert.equal(evidence.outputGi.capacityProfile.invalidLatest,0);save();console.log(`PASS independent receiver all ${outputPoints} GI values and qualities`);
  }
  const catalog=async name=>api('/api/v1/runtime/catalog/points?'+new URLSearchParams({projectId,purpose:'realtime',q:name,limit:'100'}),null,'GET');
  // Read the generated stable IDs from the authorized catalog, never invent IDs.
   const tail=await catalog(`point-${String(pointCount-1).padStart(6,'0')}`);evidence.tail=tail;assert.equal(tail.points.length,1);const tailId=tail.points[0].pointId;
  const changeStart=Date.now();
  evidence.sourceSubmissions={completed:0,queueFullRetries:0};
   for(let first=0;first<pointCount;first+=200){const r=await control('partition-history-update',{first,count:200,step:1});assert.equal(r.completed,200);evidence.sourceSubmissions.completed+=r.completed;evidence.sourceSubmissions.queueFullRetries+=r.queueFullRetries;await delay(100);}
  if(historyEnabled) {
    inventory=await until(async()=>{const v=await control('partition-history-inventory');return v.ok&&v.points===expectedLivePoints?v:false;},'all 100000 original changes persisted',300000);
    assert.equal(inventory.rows,expectedLivePoints);evidence.historyMs=Date.now()-changeStart;evidence.firstHistory=inventory;
    inventory=await control('partition-history-inventory',{verify:true});assert.equal(inventory.checked,expectedLivePoints);assert.equal(inventory.invalid,0);evidence.verifiedHistory=inventory;save();
    console.log('PASS all realtime history points individually decoded and checked',expectedLivePoints,evidence.historyMs);
    if(outputEnabled) {evidence.outputChanges=await until(()=>{const s=receiverStatus();return s?.capacityProfile?.changed===outputPoints?s:false;},'all output changes',120000);save();}
    if(centralSelected){
      if(centralSoe){
        inventory=await until(async()=>{const v=await control('partition-history-inventory');return v.eventRows===80&&v.eventPoints===80?v:false;},'80 selected device SOE events',60000);
        evidence.firstSoe=inventory;
        const repeat=await control('partition-history-update',{first:0,count:80,step:1});assert.equal(repeat.completed,80);
        inventory=await until(async()=>{const v=await control('partition-history-inventory');return v.eventRows===160&&v.eventPoints===80?v:false;},'80 additional equal-valued device SOE events',60000);
        assert.equal(inventory.rows,3000);evidence.repeatSoe=inventory;
        evidence.soeQuery=await api('/api/v1/history/events?'+new URLSearchParams({projectId,pointId:selectedIds[0],fromSeconds:String(Math.floor(started/1000)-5),fromNanos:'0',throughSeconds:String(Math.floor(Date.now()/1000)+2),throughNanos:'0',limit:'100'}),null,'GET');
        assert.equal(evidence.soeQuery.samples.length,2);assert.ok(evidence.soeQuery.samples.every(s=>s.event.sourceTime));save();
      }
      const history=await api('/api/v1/history/points?'+new URLSearchParams({projectId,pointId:selectedIds[0],fromSeconds:String(Math.floor(started/1000)-5),fromNanos:'0',throughSeconds:String(Math.floor(Date.now()/1000)+2),throughNanos:'0',limit:'100'}),null,'GET');
      assert.equal(history.samples.length,1);evidence.selectedHistory=history;
      const notSelected=await catalog('point-0300');const unselectedId=notSelected.points.find(p=>!selectedIds.includes(p.pointId))?.pointId;assert.ok(unselectedId);
      const unselected=await api('/api/v1/history/points?'+new URLSearchParams({projectId,pointId:unselectedId,fromSeconds:String(Math.floor(started/1000)-5),fromNanos:'0',throughSeconds:String(Math.floor(Date.now()/1000)+2),throughNanos:'0',limit:'100'}),null,'GET');
      assert.equal(unselected.samples.length,0);evidence.unselectedHistory=unselected;save();
      const periodicStart=Date.now();await control('partition-history-update',{first:pointCount-80,count:80,step:2});await delay(2000);inventory=await control('partition-history-inventory');assert.equal(inventory.rows,3000);
      await delay(Math.max(0,61000-(Date.now()-periodicStart)));await control('partition-history-update',{first:pointCount-80,count:80,step:3});
      inventory=await until(async()=>{const v=await control('partition-history-inventory');return v.rows===3080?v:false;},'selected analog 60-second observations',30000);evidence.periodicHistory=inventory;
      const analogHistory=await api('/api/v1/history/points?'+new URLSearchParams({projectId,pointId:tailId,fromSeconds:String(Math.floor(started/1000)-5),fromNanos:'0',throughSeconds:String(Math.floor(Date.now()/1000)+2),throughNanos:'0',limit:'100'}),null,'GET');assert.deepEqual(analogHistory.samples.map(s=>s.point.value.value),[90,92]);evidence.analogHistory=analogHistory;save();
      const date=new Intl.DateTimeFormat('en-CA',{timeZone:'Asia/Shanghai',year:'numeric',month:'2-digit',day:'2-digit'}).format(new Date());
      evidence.reports={};for(const kind of ['hourly','statistics','alarms','soe']){
        const operationId='selected-history-'+kind;
        await api('/api/v1/reports',{schemaVersion:1,action:'create',projectId,operationId,kind,fromDate:date,throughDate:date,pointIds:[selectedIds[0]],toleranceMinutes:5});
        const task=await until(async()=>{const t=await api('/api/v1/reports/task?'+new URLSearchParams({projectId,operationId}),null,'GET');if(t.state==='failed')throw Error(JSON.stringify(t));return t.state==='completed'?t:false;},kind+' report',120000);
        if(centralSoe&&kind==='soe')assert.equal(task.rowCount,2);
        const file=await context.request.get(origin+'/api/v1/reports/download?'+new URLSearchParams({projectId,operationId}),{headers});assert.equal(file.status(),200);const bytes=await file.body();assert.equal(bytes.subarray(0,2).toString(),'PK');
        evidence.reports[kind]={rows:task.rowCount,bytes:bytes.length};save();
      }
    }else{
    // A fresh equal-valued state and an analog change before 60s do not create rows.
    const baseline=Date.now();await control('partition-history-update',{first:pointCount-80,count:80,step:2});
    evidence.repeatSoeSubmission=await control('partition-history-update',{first:0,count:80,step:1});assert.equal(evidence.repeatSoeSubmission.completed,80);save();await delay(2000);
    inventory=await control('partition-history-inventory');assert.equal(inventory.rows,expectedLivePoints);evidence.policySkipped=true;save();
    await delay(Math.max(0,61000-(Date.now()-baseline)));
    await control('partition-history-update',{first:pointCount-80,count:80,step:3});
    inventory=await until(async()=>{const v=await control('partition-history-inventory');return v.rows===expectedLivePoints+80?v:false;},'60s new-observation analog history',30000);
    const history=await api('/api/v1/history/points?'+new URLSearchParams({projectId,pointId:tailId,fromSeconds:String(Math.floor(started/1000)-5),fromNanos:'0',throughSeconds:String(Math.floor(Date.now()/1000)+2),throughNanos:'0',limit:'100'}),null,'GET');
    assert.equal(history.samples.length,2);assert.deepEqual(history.samples.map(s=>s.point.value.value),[90,92]);assert.ok(history.samples.every(s=>s.point.sourceTime===null));evidence.tailHistory=history;evidence.periodicHistory=inventory;
    evidence.tailRealtime=await api('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId:'loop-node',pointId:tailId}),null,'GET');
    assert.equal(evidence.tailRealtime.point.value.value,92);assert.equal(evidence.tailRealtime.point.sourceTime,null);
    }
  } else {
    // Forwarding is realtime only: 60000 changes must not create any history row.
    inventory=await control('partition-history-inventory');
    assert.equal(inventory.rows,0,'forward changes must not write realtime history');
    assert.equal(inventory.points??0,0,'forward changes must not write history points');
    evidence.noHistoryDuringChanges=inventory;
    if(outputEnabled) {
      evidence.outputChanges=await until(()=>{const s=receiverStatus();return s?.capacityProfile?.changed===outputPoints?s:false;},'all output changes',120000);
      await control('partition-history-update',{first:pointCount-80,count:80,step:3});
      evidence.outputFinal=await until(()=>{const s=receiverStatus();return s?.capacityProfile?.changed===outputSinglePoints&&s.capacityProfile.finalAnalog===outputAnalogPoints?s:false;},'final analog output values',30000);
    } else {
      await control('partition-history-update',{first:pointCount-80,count:80,step:3});
    }
    evidence.noHistoryAfterChanges=await control('partition-history-inventory');
    assert.equal(evidence.noHistoryAfterChanges.rows,0,'forward snapshots and changes must not write history');
    evidence.tailRealtime=await until(async()=>{const r=await api('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId:'loop-node',pointId:tailId}),null,'GET');return r.point?.value?.value===92?r:false;},'forward tail realtime value',30000);
    assert.equal(evidence.tailRealtime.point.sourceTime,null);
  }
  if(joint) {
    const samplePoint=evidence.alarmPoints[0].pointId;
    evidence.soeQuery=await until(async()=>{const result=await api('/api/v1/history/events?'+new URLSearchParams({projectId,pointId:samplePoint,fromSeconds:String(Math.floor(started/1000)-5),fromNanos:'0',throughSeconds:String(Math.floor(Date.now()/1000)+2),throughNanos:'0',limit:'100'}),null,'GET');return result.samples.length?result:false;},'queryable SOE history');
    assert.equal(evidence.soeQuery.samples.length,1);assert.ok(evidence.soeQuery.samples[0].event.sourceTime);
    evidence.alarmQuery=await until(async()=>{const r=await api('/api/v1/alarms/states?'+new URLSearchParams({projectId}),null,'GET');return r.states.length===80&&r.states.every(x=>x.state.synchronized&&!x.state.indeterminate)?r:false;},'80 queryable synchronized alarm states');
    for(const record of evidence.alarmQuery.states)assert.equal(record.state.active,Number(record.rule.ruleId.slice(-6))%2!==0);

  }
  evidence.health=await api('/api/v1/health',null,'GET');save();
  if(outputEnabled&&historyEnabled) {evidence.outputFinal=await until(()=>{const s=receiverStatus();return s?.capacityProfile?.changed===outputSinglePoints&&s.capacityProfile.finalAnalog===outputAnalogPoints?s:false;},'final analog output values',30000);save();}
  if(joint){
    evidence.initialSoeDurable=await until(async()=>{const s=await control('partition-joint-inventory');evidence.initialSoeCheck=s;save();return s.ok&&s.events===160&&s.eventHistoryLag===0?s:false;},'all 160 initial and repeat SOE observations durable',60000);save();
  }
  // Both services restart from the original completed publication; snapshots add no history.
  await control('scada-stop');await control('forward-stop');await control('scada-start');await control('forward-start');
  await until(async()=>{try{return (await fetch(`http://127.0.0.1:${info.httpPort}/api/v1/health`,{signal:AbortSignal.timeout(1000)})).ok;}catch{return false;}},'restarted center HTTP readiness',180000);
  const relogin=await context.request.post(origin+'/api/v1/auth/login',{headers:{Origin:origin,'Content-Type':'application/json'},data:{schemaVersion:'1',username:'admin',password:'admin123'}});assert.equal(relogin.status(),200);headers['X-CSRF-Token']=(await relogin.json()).csrfToken;
  const original=await api('/api/v1/publication-batches?'+new URLSearchParams({projectId,batchId:evidence.batchId}),null,'GET');assert.ok(original.nodes.every(n=>n.taskStatus==='completed'));
  // Reconcile is the existing explicit read/ready recovery operation. It must never re-activate completed tasks.
  const restartOperation='history-restart-original-check';
  const restartResponse=await context.request.post(origin+'/api/v1/publication-batches/reconcile',{headers,data:{schemaVersion:1,projectId,batchId:evidence.batchId,operationId:restartOperation,expectedBatchRowVersion:original.rowVersion}});
  const restartBody=await restartResponse.json();evidence.restartReconcile={status:restartResponse.status(),body:restartBody};save();
  assert.ok(restartResponse.ok()||(restartResponse.status()===503&&restartBody.code==='SCOPE_RESULT_UNKNOWN'),JSON.stringify(evidence.restartReconcile));
  // Closing/reloading scope may withhold the write response. Read its original
  // operation receipt; never repeat the mutation or infer success from a 503.
  async function recoveryRead(route){
    for(let attempt=0;attempt<2;attempt++){
      const r=await context.request.get(origin+route,{headers});const b=await r.json();
      if(attempt===0&&r.status()===401&&b.code==='AUTH_SESSION_INVALID'){
        // A two-hour run exceeds the normal 30-minute idle session policy.
        // Authenticate again before retrying this read; never replay a write.
        const login=await context.request.post(origin+'/api/v1/auth/login',{headers:{Origin:origin,'Content-Type':'application/json'},data:{schemaVersion:'1',username:'admin',password:'admin123'}});
        assert.equal(login.status(),200);headers['X-CSRF-Token']=(await login.json()).csrfToken;
        evidence.readSessionRenewals=(evidence.readSessionRenewals||0)+1;save();continue;
      }
      if((r.status()===403&&b.code==='SCOPE_CHANGED')||(r.status()===503&&b.code==='AUTH_BUSY'))return false;
      assert.ok(r.ok(),JSON.stringify(b));return b;
    }
  }
  evidence.restartReceipt=await until(()=>recoveryRead('/api/v1/publication-batches/operations?'+new URLSearchParams({projectId,operationId:restartOperation})),'original recovery operation receipt',30000);
  assert.equal(evidence.restartReceipt.operationReceipt,true);assert.equal(evidence.restartReceipt.queriedOperationId,restartOperation);assert.equal(evidence.restartReceipt.batchId,evidence.batchId);
  evidence.restartedBatch=await until(async()=>{const r=await recoveryRead('/api/v1/publication-batches?'+new URLSearchParams({projectId,batchId:evidence.batchId}));return r&&r.runtimeReady?r:false;},'original batch ready after both process restarts',180000);
  assert.deepEqual(evidence.restartedBatch.nodes.map(n=>n.taskRowVersion),original.nodes.map(n=>n.taskRowVersion));
  if(historyEnabled) {
    inventory=await control('partition-history-inventory',{verify:true});assert.equal(inventory.rows,expectedLivePoints+80);assert.equal(inventory.invalid,0);evidence.restartHistory=inventory;
    if(centralSoe){assert.equal(inventory.eventRows,160);assert.equal(inventory.eventPoints,80);}
  } else {
    inventory=await control('partition-history-inventory');
    assert.equal(inventory.rows,0,'restart must not manufacture forward history');
    evidence.restartNoHistory=inventory;
  }
  if(outputEnabled) {evidence.outputRestart=await until(()=>{const s=receiverStatus();return s?.connected&&Number(s.connections)>=2&&Number(s.generalInterrogationsCompleted)>=2&&s.capacityProfile.lastGiUnique===outputPoints&&s.capacityProfile.changed===outputSinglePoints&&s.capacityProfile.finalAnalog===outputAnalogPoints?s:false;},'receiver reconnection and full GI',180000);save();}
  if(joint)await require('./partition_joint.cjs')({seconds:enduranceSeconds,control,until,evidence,save,receiverStatus,
    stopReceiver:async()=>{receiver.kill('SIGTERM');await exit(receiver);},
    startReceiver:async()=>{fs.rmSync(path.join(receiverDir,'status.json'),{force:true});receiver=spawn(path.resolve(path.dirname(process.argv[2]),'../simulators/powercomm-104-receiver'),['--port',String(outputPort),'--state-dir',receiverDir,'--points-per-channel',String(rowsPerSource),'--verify-partition-history'],{stdio:['ignore','ignore','pipe']});receiver.stderr.on('data',()=>{});},
    readiness:async()=>recoveryRead('/api/v1/publication-batches?'+new URLSearchParams({projectId,batchId:evidence.batchId})),
    recover:async label=>{
      await until(async()=>{try{return(await fetch(`http://127.0.0.1:${info.httpPort}/api/v1/health`,{signal:AbortSignal.timeout(1000)})).ok;}catch{return false;}},'joint center health',180000);
      const r=await context.request.post(origin+'/api/v1/auth/login',{headers:{Origin:origin,'Content-Type':'application/json'},data:{schemaVersion:'1',username:'admin',password:'admin123'}});assert.equal(r.status(),200);headers['X-CSRF-Token']=(await r.json()).csrfToken;
      const batch=await api('/api/v1/publication-batches?'+new URLSearchParams({projectId,batchId:evidence.batchId}),null,'GET');
      const op='joint-recover-'+label;
      const response=await context.request.post(origin+'/api/v1/publication-batches/reconcile',{headers,data:{schemaVersion:1,projectId,batchId:evidence.batchId,operationId:op,expectedBatchRowVersion:batch.rowVersion}});const body=await response.json();
      assert.ok(response.ok()||(response.status()===503&&body.code==='SCOPE_RESULT_UNKNOWN'),JSON.stringify(body));
      const receipt=await until(()=>recoveryRead('/api/v1/publication-batches/operations?'+new URLSearchParams({projectId,operationId:op})),'joint original recovery receipt',60000);
      assert.equal(receipt.operationReceipt,true);assert.equal(receipt.batchId,evidence.batchId);assert.equal(receipt.queriedOperationId,op);
      const recovered=await until(async()=>{const b=await recoveryRead('/api/v1/publication-batches?'+new URLSearchParams({projectId,batchId:evidence.batchId}));return b?.runtimeReady?b:false;},'joint all partitions ready',240000);
      assert.ok(recovered.nodes.every(n=>n.taskStatus==='completed'));
      assert.deepEqual(recovered.nodes.map(n=>n.taskRowVersion),evidence.restartedBatch.nodes.map(n=>n.taskRowVersion));
      (evidence.joint.recoveries??=[]).push({label,operationId:op,batchId:recovered.batchId,taskVersions:recovered.nodes.map(n=>n.taskRowVersion),runtimeReady:recovered.runtimeReady});save();
    }});
  if(joint&&enduranceSeconds){
    const cycles=evidence.joint.final.source.cycles;
    evidence.joint.finalAlarmQuery=await until(async()=>{
      const r=await api('/api/v1/alarms/states?'+new URLSearchParams({projectId}),null,'GET');
      return r.states.length===80&&r.states.every(x=>x.state.synchronized&&!x.state.indeterminate
        &&x.state.active===((cycles-1+Number(x.rule.ruleId.slice(-6)))%2===0))?r:false;
    },'all 80 final alarm states match source values',30000);save();
  }
   if(centralSelected){
     await page.goto(origin+'/ops');await page.locator('#ops-tab-history').click();const directoryView=page.getByRole('region',{name:'历史数据浏览',exact:true});await directoryView.waitFor({timeout:30000});
     await until(async()=>await directoryView.getByRole('button',{name:'下一页',exact:true}).isEnabled(),'history first bounded page',60000);
     await directoryView.getByRole('button',{name:'下一页',exact:true}).click();await until(async()=>await directoryView.getByRole('button',{name:'上一页',exact:true}).isEnabled(),'history second bounded page',60000);
     evidence.historyDirectoryPaging=true;save();
   }
   if(forward80){
     await page.goto(origin+'/ops');await page.getByRole('region',{name:'实时数据浏览',exact:true}).waitFor({timeout:30000});
     await page.getByRole('button',{name:'下一页',exact:true}).click({timeout:30000});
     await until(async()=>await page.getByRole('button',{name:'上一页',exact:true}).isEnabled(),'second bounded page');
     await page.getByRole('button',{name:'上一页',exact:true}).click();
     await page.locator('.pc-runtime-tree-item').filter({hasText:'十万点统一104出口'}).click();
     const search=page.getByRole('searchbox',{name:'搜索点名',exact:true});
     await search.fill('point-059999');await search.press('Enter');
     await until(async()=>{const row=page.getByRole('row').filter({hasText:'point-059999'});if(await row.count()!==1)return false;const cells=await row.getByRole('cell').allTextContents();return cells.some(value=>/^92(?:\.0+)?(?:\s*kV)?$/.test(value.trim()))&&cells.some(value=>value.includes('当前有效'));},'forward tail realtime value',30000);
     evidence.runtimeText=await page.locator('.pc-data-app').innerText();assert.ok(evidence.runtimeText.includes('92'));evidence.boundedPaging=true;
     await page.screenshot({path:path.join(directory,'runtime.png'),fullPage:true});
   }
   evidence.errors=errors;evidence.historyMode=historyEnabled?'enabled':'disabled';assert.deepEqual(errors,[]);evidence.complete=true;save();console.log('PASS normal import, policies, publication, history treatment and restart',pointCount,evidence.historyMode);
 }catch(e){evidence.failure=String(e.stack);save();if(info&&joint){for(const action of ['partition-joint-status','partition-joint-inventory','event-status']){try{(evidence.failureDiagnostics??={})[action]=await control(action);}catch{} }try{evidence.failureHealth=await(await fetch(`http://127.0.0.1:${info.httpPort}/api/v1/health`,{signal:AbortSignal.timeout(3000)})).json();}catch{}save();}if(page)evidence.pageText=await page.locator('body').textContent().catch(()=> '');save();if(page)await page.screenshot({path:path.join(directory,'failure.png'),fullPage:true}).catch(()=>{});if(info)for(const k of ['scadaLog','forwardLog'])if(info[k]&&fs.existsSync(info[k]))fs.copyFileSync(info[k],path.join(directory,k+'.log'));console.error(fixtureErrors);throw e;}
 finally{clearInterval(progressTimer);if(info)for(const k of ['scadaLog','forwardLog'])if(info[k]&&fs.existsSync(info[k]))fs.copyFileSync(info[k],path.join(directory,k+'.log'));receiver?.kill('SIGTERM');await exit(receiver);await browser?.close();if(info)await control('quit').catch(()=>{});try{await exit(fixture);}finally{for(const s of sockets)s.destroy();await new Promise(r=>proxy.close(r));}}
})().catch(e=>{console.error(e);process.exitCode=1;});
