'use strict';
// Disposable real-service test: one source above the old per-partition limit.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),net=require('node:net'),tls=require('node:tls');
const {spawn}=require('node:child_process'),{chromium}=require('playwright');
const delay=ms=>new Promise(r=>setTimeout(r,ms));
async function until(fn,label,ms=30000){const end=Date.now()+ms;let last;while(Date.now()<end){last=await fn();if(last)return last;await delay(250);}throw Error(`Timeout ${label}: ${JSON.stringify(last)}`);}
async function port(){const s=net.createServer();await new Promise(r=>s.listen(0,'127.0.0.1',r));const n=s.address().port;await new Promise(r=>s.close(r));return n;}
(async()=>{
 assert.ok(process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE?.startsWith('powercommscada_loop_'));
 assert.equal(process.env.POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION,'1');
 const directory=path.resolve(process.env.POWERCOMMSCADA_FORWARD_EXTENDED_EVIDENCE||'.build/forward-extended/e2e');fs.mkdirSync(directory,{recursive:true});
 const legacy=process.env.POWERCOMMSCADA_FORWARD_EXTENDED_LEGACY==='1',output=process.env.POWERCOMMSCADA_FORWARD_EXTENDED_OUTPUT==='1',offline=process.env.POWERCOMMSCADA_FORWARD_OFFLINE==='1';
 if(offline)assert.ok(legacy&&output,'offline test requires the single-node IEC104 output path');
 const workbook=process.env.POWERCOMMSCADA_FORWARD_PLANT_C_WORKBOOK,plantC=!!workbook,central=process.env.POWERCOMMSCADA_IMPORT_UNIFIED_CENTRAL==='1';
 if(central)assert.ok(!output,'central test does not configure forwarding on the acquisition page');
 let fixture,info,browser,page,receiver,receiverDir,sourceProxy,errors='';const sockets=new Set(),evidence={complete:false};
 const save=()=>fs.writeFileSync(path.join(directory,'result.json'),JSON.stringify(evidence,null,2));
 const proxy=tls.createServer(s=>{if(!info)return s.destroy();const u=net.connect(info.httpPort,'127.0.0.1');for(const x of [s,u]){sockets.add(x);x.on('error',()=>{s.destroy();u.destroy();});x.on('close',()=>sockets.delete(x));}s.pipe(u).pipe(s);});proxy.on('tlsClientError',()=>{});await new Promise(r=>proxy.listen(0,'127.0.0.1',r));const origin=`https://127.0.0.1:${proxy.address().port}`;
 const control=async(action,fields={})=>{const r=await fetch(`http://127.0.0.1:${info.controlPort}/control`,{method:'POST',headers:{'X-Test-Token':info.controlToken,'Content-Type':'application/json'},body:JSON.stringify({action,...fields}),signal:AbortSignal.timeout(60000)});assert.equal(r.status,200,action);return r.json();};
 try {
  fixture=spawn(process.argv[2],[],{env:{...process.env,POWERCOMMSCADA_LOOP_ORIGIN:origin,POWERCOMMSCADA_LOOP_FIXED_ADMIN:'1',POWERCOMMSCADA_LOOP_FORWARD_EXTENDED:'1',POWERCOMMSCADA_LOOP_FORWARD_EXTENDED_LEGACY:legacy?'1':'0',POWERCOMMSCADA_FORWARD_PLANT_C:plantC?'1':'0',POWERCOMMSCADA_LOOP_LIFETIME_MS:'900000'},stdio:['ignore','pipe','pipe']});fixture.stderr.on('data',x=>errors=(errors+x).slice(-12000));
  info=await new Promise((resolve,reject)=>{let out='';const t=setTimeout(()=>reject(Error('fixture startup timeout')),180000);fixture.once('exit',c=>{clearTimeout(t);reject(Error(`fixture exit ${c}: ${errors}`));});fixture.stdout.on('data',x=>{out+=x;const i=out.indexOf('\n');if(i>=0){clearTimeout(t);resolve(JSON.parse(out.slice(0,i)));}});});
  await until(async()=>{try{return (await fetch(`http://127.0.0.1:${info.httpPort}/api/v1/health`,{signal:AbortSignal.timeout(1000)})).ok;}catch{return false;}},'health');proxy.setSecureContext({key:fs.readFileSync(info.key),cert:fs.readFileSync(info.certificate)});
  browser=await chromium.launch({headless:true,executablePath:process.env.POWERCOMMSCADA_TEST_BROWSER||'/usr/bin/google-chrome'});const context=await browser.newContext({ignoreHTTPSErrors:true,viewport:{width:1440,height:1000}});page=await context.newPage();page.setDefaultTimeout(15000);const pageErrors=[];page.on('pageerror',e=>pageErrors.push(e.message));
  await page.goto(origin+'/login');const business=page.getByRole('radio',{name:central?'集控系统':'采集转发'});if(await business.isVisible())await business.check();await page.locator('#password').fill('admin123');const logging=page.waitForResponse(r=>r.url().endsWith('/api/v1/auth/login')&&r.request().method()==='POST');await page.locator('#login-button').click();const logged=await logging;assert.equal(logged.status(),200);const login=await logged.json();
  assert.equal((await control('forward-extended-setup')).registered,true);await control('forward-start');
  await page.getByRole('region',{name:'采集区域'}).waitFor({timeout:60000});const region=page.getByRole('region',{name:'采集区域'});
  const sourcePort=offline?await port():info.devicePort;
  await region.getByRole('textbox',{name:'采集通道装置 IP 地址'}).fill('127.0.0.1');await region.getByText('连接高级设置').click();await region.getByRole('spinbutton',{name:'采集通道端口'}).fill(String(sourcePort));await region.getByRole('spinbutton',{name:'采集通道公共地址'}).fill('1');
  let csv='sourcePointId,name,type,ioa,typeId,unit\n';for(let i=1;i<=10000;i++)csv+=`source-${i},point-${String(i).padStart(5,'0')},single_point,${i},1,\n`;
  await region.getByLabel('装置 1 的点表').setInputFiles(plantC?workbook:{name:'points.csv',mimeType:'text/csv',buffer:Buffer.from(csv)});
  let outputPort;
  if(output){outputPort=await port();const target=page.getByRole('region',{name:'转发目标 1'});await target.getByLabel('转发目标 1 协议').selectOption('iec104Server');
    await target.getByLabel('转发目标 1 本机监听 IP').fill('127.0.0.1');await target.getByText('连接高级设置').click();
    await target.getByLabel('转发目标 1 监听端口').fill(String(outputPort));}
  console.log('PASS signed in and supplied one 10000-point source');
  const responses=[];page.on('response',async r=>{if(!/draft-artifacts|publication-batches|publication-tasks|activation-tasks|engineering\/generate/.test(r.url()))return;try{responses.push({url:r.url(),status:r.status(),body:await r.json()});}catch{}});
  const began=Date.now();await page.getByRole('button',{name:'发布',exact:true}).first().click();
  await until(async()=>{if(legacy?responses.some(r=>r.status===200&&r.body?.status==='completed'&&/publication-tasks/.test(r.url)):responses.some(r=>r.body?.status==='ready'&&r.body?.runtimeReady===true&&/publication-batches/.test(r.url)))return true;const msg=await page.locator('[role=alert]').allTextContents();if(msg.some(x=>/未启用|失败|无效|超过快捷生成|需要核对/.test(x)))throw Error(msg.join('\n'));return false;},'one-source publication ready',300000);
  if(central)await page.getByRole('button',{name:'查看实时数据'}).click();else await page.waitForURL('**/ops',{timeout:30000});
  evidence.readyMs=Date.now()-began;
  const headers={'Origin':origin,'X-CSRF-Token':login.csrfToken};async function get(route){
    for(let attempt=0;attempt<120;++attempt){const r=await context.request.get(origin+route,{headers});const body=await r.json();
      if((r.status()===403&&body.code==='SCOPE_CHANGED')||(r.status()===503&&body.code==='AUTH_BUSY')||(r.status()===404&&body.code==='POINT_NOT_FOUND')){await delay(500);continue;}
      assert.ok(r.ok(),`${r.status()} ${JSON.stringify(body)}`);return body;}
    throw Error('Read did not recover after publication: '+route);
  }
  if(legacy){evidence.task=responses.findLast(r=>r.status===200&&r.body?.status==='completed'&&/publication-tasks/.test(r.url)).body;}
  else {evidence.batchId=responses.findLast(r=>r.body?.status==='ready'&&r.body?.runtimeReady===true&&/publication-batches/.test(r.url)).body.batchId;evidence.batch=await get('/api/v1/publication-batches?'+new URLSearchParams({projectId:'default-project',batchId:evidence.batchId}));assert.equal(evidence.batch.runtimeReady,true);assert.equal(evidence.batch.nodes[0].readyProof.inputCount,'10000');assert.equal(evidence.batch.nodes[0].readyProof.partitions.length,1);assert.equal(evidence.batch.nodes[0].readyProof.partitions[0][5],'10000');}
  if(offline){
    // Publish while the input port has no listener, then prove the output is
    // listening before bringing the simulated source online on that same port.
    await until(()=>new Promise(resolve=>{const s=net.connect(outputPort,'127.0.0.1');s.on('connect',()=>{s.destroy();resolve(true);});s.on('error',()=>resolve(false));}),'output listener while input offline',30000);
    evidence.publishedWhileInputOffline=true;
    const offlineHoldMs=Number(process.env.POWERCOMMSCADA_FORWARD_OFFLINE_HOLD_MS||0);
    if(offlineHoldMs){
      await delay(offlineHoldMs);
      await until(()=>new Promise(resolve=>{const s=net.connect(outputPort,'127.0.0.1');s.on('connect',()=>{s.destroy();resolve(true);});s.on('error',()=>resolve(false));}),'output listener after offline hold',10000);
      evidence.offlineHoldMs=offlineHoldMs;
    }
    sourceProxy=net.createServer(s=>{const u=net.connect(info.devicePort,'127.0.0.1');for(const x of [s,u]){sockets.add(x);x.on('error',()=>{s.destroy();u.destroy();});x.on('close',()=>sockets.delete(x));}s.pipe(u).pipe(s);});
    await new Promise(r=>sourceProxy.listen(sourcePort,'127.0.0.1',r));
  }
  const catalog=await get('/api/v1/runtime/catalog/points?'+new URLSearchParams({projectId:'default-project',purpose:'realtime',q:plantC?'PLANT_C_AI_05000':'point-10000',limit:'100'}));assert.equal(catalog.points.length,1);const pointId=catalog.points[0].pointId;
  if(plantC){const status=await get('/api/v1/runtime/catalog/points?'+new URLSearchParams({projectId:'default-project',purpose:'realtime',q:'PLANT_C_DI_05000',limit:'100'}));assert.equal(status.points.length,1);const route='/api/v1/realtime/points/latest?'+new URLSearchParams({projectId:'default-project',nodeId:'loop-node',pointId:status.points[0].pointId});evidence.statusInitial=await until(async()=>{const result=await get(route);return result.point?.value?.value===true?result:false;},'status tail initial value',120000);}
  const initialValue=plantC?500:true,changedValue=plantC?501.25:false,changedIoa=plantC?21384:10000;
  const latest='/api/v1/realtime/points/latest?'+new URLSearchParams({projectId:'default-project',nodeId:'loop-node',pointId});evidence.initial=await until(async()=>{const r=await get(latest);return r.point?.value?.value===initialValue?r:false;},'tail initial value',120000);
  if(!output){
    const channels=await get('/api/v1/runtime/catalog/channels?'+new URLSearchParams({projectId:'default-project',purpose:'realtime',limit:'100'}));
    assert.equal(channels.channels.length,1);const channel=channels.channels[0];
    evidence.acquisitionObservation=await until(async()=>{const result=await get('/api/v1/forwarding/runtime?'+new URLSearchParams({projectId:'default-project'}));evidence.lastRuntimeObservation=result;const node=result.nodes.find(n=>n.nodeId===channel.nodeId);const row=node?.observation?.runtimeStatistics?.find(r=>r.channelId===channel.channelId);return node?.observation?.status==='current'&&row?.state==='running'?{nodeId:node.nodeId,status:node.observation.status,state:row.state}:false;},'acquisition runtime without forwarding',30000);
    if(!central)await page.getByRole('button',{name:/采集通道.*运行中/}).waitFor({timeout:30000});
  }
  const receiverStatus=()=>{try{return JSON.parse(fs.readFileSync(path.join(receiverDir,'status.json'),'utf8'));}catch{return null;}};
  if(output){receiverDir=path.join(directory,'receiver');fs.mkdirSync(receiverDir,{recursive:true});
    receiver=spawn(path.resolve(path.dirname(process.argv[2]),'../simulators/powercomm-104-receiver'),['--port',String(outputPort),'--state-dir',receiverDir,...(plantC?['--verify-plant-c']:['--verify-single-source','10000'])],{stdio:['ignore','ignore','pipe']});receiver.stderr.on('data',()=>{});
    evidence.outputInitial=await until(()=>{const s=receiverStatus();return s?.capacityProfile?.unique===10000&&s.capacityProfile.lastGiUnique===10000&&s.capacityProfile.initial===10000?s:false;},'all 10000 IEC104 output values',180000);
    assert.equal(evidence.outputInitial.capacityProfile.invalidLatest,0);
  }
  await control('forward-extended-update',{ioa:changedIoa,value:changedValue});evidence.changed=await until(async()=>{const result=await get(latest);return result.point?.value?.value===changedValue?result:false;},'tail update',30000);
  if(output)evidence.outputChanged=await until(()=>{const s=receiverStatus();return s?.capacityProfile?.changed===1?s:false;},'IEC104 tail update',30000);
  if(legacy){
    await control('scada-stop');await control('forward-stop');await control('scada-start');await control('forward-start');
    await until(async()=>{try{return (await fetch(`http://127.0.0.1:${info.httpPort}/api/v1/health`,{signal:AbortSignal.timeout(1000)})).ok;}catch{return false;}},'restarted service health',180000);
    const relogin=await context.request.post(origin+'/api/v1/auth/login',{headers:{Origin:origin,'Content-Type':'application/json'},data:{schemaVersion:'1',username:'admin',password:'admin123'}});
    assert.equal(relogin.status(),200);headers['X-CSRF-Token']=(await relogin.json()).csrfToken;
    evidence.restartedTask=await get('/api/v1/publication-tasks?'+new URLSearchParams({projectId:'default-project',publicationId:evidence.task.publicationId}));
    assert.equal(evidence.restartedTask.status,'completed');assert.equal(evidence.restartedTask.rowVersion,evidence.task.rowVersion);
    evidence.restartedValue=await until(async()=>{const r=await get(latest);return r.point?.value?.value===changedValue?r:false;},'tail value after both service restarts',180000);
    if(output)evidence.outputRestart=await until(()=>{const s=receiverStatus();return s?.connected&&Number(s.connections)>=2&&s.capacityProfile.lastGiUnique===10000&&s.capacityProfile.changed===1?s:false;},'IEC104 output full GI after restart',180000);
  }
  evidence.responses=responses;evidence.pageErrors=pageErrors;evidence.mode=legacy?'legacy':'partitioned';evidence.business=central?'central':'forward';evidence.workbook=plantC?'PLANT_C':'synthetic';assert.deepEqual(pageErrors,[]);evidence.complete=true;save();await page.screenshot({path:path.join(directory,'publication.png'),fullPage:true});console.log('PASS one-click publication, single 10000-point source and live tail update',evidence.business,evidence.mode,evidence.workbook,evidence.readyMs);
 }catch(e){evidence.failure=String(e.stack);if(page)evidence.pageText=await page.locator('body').innerText().catch(()=> '');save();if(page)await page.screenshot({path:path.join(directory,'failure.png'),fullPage:true}).catch(()=>{});console.error(errors);throw e;}
 finally{if(info)for(const k of ['scadaLog','forwardLog'])if(info[k]&&fs.existsSync(info[k]))fs.copyFileSync(info[k],path.join(directory,k+'.log'));if(receiver&&receiver.exitCode===null){receiver.kill('SIGTERM');await Promise.race([new Promise(r=>receiver.once('exit',r)),delay(5000)]);}await browser?.close();if(info)await control('quit').catch(()=>{});if(fixture&&fixture.exitCode===null&&fixture.signalCode===null){await Promise.race([new Promise(r=>fixture.once('exit',r)),delay(30000)]);if(fixture.exitCode===null&&fixture.signalCode===null)fixture.kill('SIGTERM');}for(const s of sockets)s.destroy();if(sourceProxy)await new Promise(r=>sourceProxy.close(r));await new Promise(r=>proxy.close(r));}
})().catch(e=>{console.error(e);process.exitCode=1;});
