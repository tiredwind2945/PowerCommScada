'use strict';
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),{setTimeout:delay}=require('node:timers/promises');
exports.run=async function({page,context,origin,login,createdPoint,clickApi,showPublication,readPublication,readPoint,status,control,until,enterRestoredWorkspace}){
 const {generateCollectorPack,sampleCollectorRows}=await import('../../web/features/screens/collector-generator.mjs');
 const {createElement}=await import('../../web/features/screens/model.mjs');
 const {createDirectory,createStation,createEquipment,validateDirectory}=await import('../../web/features/equipment/model.mjs');
 const seconds=Number(process.env.POWERCOMMSCADA_LOOP_COLLECTOR_SECONDS||1800),directory=path.resolve(process.env.POWERCOMMSCADA_COLLECTOR_EVIDENCE||'.build/collector-evidence');fs.mkdirSync(directory,{recursive:true});
 const os=require('node:os');const evidence={machine:{platform:os.platform(),release:os.release(),cpu:os.cpus()[0]?.model,cores:os.cpus().length,memoryBytes:os.totalmem()},schemaVersion:1,complete:false,seconds,clients:10,overview:256,detail:32,startedAt:new Date().toISOString(),samples:[],phases:[],path:'IEC104 simulator → Forward → SCADA → shipped SVG browser',latencyMethod:'Forward received time → DOM rendered time (same host), an upper bound on center-to-display latency'};
 const save=()=>fs.writeFileSync(path.join(directory,'result.json'),JSON.stringify(evidence,null,2));
 const browserResident=()=>{
  const records=[];for(const id of fs.readdirSync('/proc').filter(id=>/^\d+$/.test(id))){try{const status=fs.readFileSync(`/proc/${id}/status`,'utf8');records.push({pid:Number(id),parent:Number(status.match(/^PPid:\s+(\d+)/m)?.[1]),name:status.match(/^Name:\s+(.+)$/m)?.[1],rss:Number(status.match(/^VmRSS:\s+(\d+)/m)?.[1]||0)*1024});}catch{}}
  const owned=new Set([process.pid]);let changed=true;while(changed){changed=false;for(const item of records)if(owned.has(item.parent)&&!owned.has(item.pid)){owned.add(item.pid);changed=true;}}
  const chrome=records.filter(item=>owned.has(item.pid)&&/^chrome/.test(item.name));
  let pssBytes=0,privateBytes=0,pssProcesses=0;
  for(const item of chrome){try{const rollup=fs.readFileSync(`/proc/${item.pid}/smaps_rollup`,'utf8');pssBytes+=Number(rollup.match(/^Pss:\s+(\d+)/m)?.[1]||0)*1024;privateBytes+=Array.from(rollup.matchAll(/^Private_(?:Clean|Dirty|Hugetlb):\s+(\d+)/gm),match=>Number(match[1])*1024).reduce((a,b)=>a+b,0);pssProcesses++;}catch{}}
  return {processes:chrome.length,rssBytes:chrome.reduce((sum,item)=>sum+item.rss,0),pssBytes,privateBytes,pssProcesses,method:'owned Chrome processes; RSS sums shared mappings repeatedly; PSS apportions shared mappings'};
 };

 const headers={Origin:origin,'X-CSRF-Token':login.csrfToken},pid=i=>i===0?'loop-point':`collector-point-${i}`;
 const pointList=await context.request.get(`${origin}/api/v1/draft-points/list?projectId=default-project&revisionId=loop-revision`);let revision=BigInt((await pointList.json()).revisionRowVersion);
 for(let i=1;i<288;i++){const r=await context.request.post(`${origin}/api/v1/draft-points`,{headers,data:{schemaVersion:'1',projectId:'default-project',revisionId:'loop-revision',pointId:pid(i),type:createdPoint.type,name:`隔离模拟点${i}`,unit:'',expectedRevisionRowVersion:String(revision),historyPolicy:null,iec104Inputs:[{...createdPoint.iec104Inputs[0],bindingId:`collector-binding-${i}`,ioa:1001+i}]}});assert.equal(r.status(),201,await r.text());revision++;}
 const binding=i=>({nodeId:'loop-node',pointId:pid(i),property:'state',unit:'',decimals:0,states:[{value:'0',meaning:'open',label:'分',color:'#16803c'},{value:'1',meaning:'closed',label:'合',color:'#c62828'}]});
 const equipment=createDirectory('default-project'),station=createStation();station.name='隔离IEC104测试站';equipment.stations.push(station);
 const rows=sampleCollectorRows().map((r,i)=>{const device=createEquipment(station.stationId);device.name=r.code;device.code=r.code;device.configurationStatus='ready';const indexes=Array.from({length:8},(_,j)=>i*8+j);if(i===0)indexes.push(...Array.from({length:32},(_,j)=>256+j));
  for(const index of indexes){device.slots.push({slotId:`slot-${index}`,name:`状态${index}`,allowedPointTypes:['single_point'],unit:'',required:true});device.pointBindings.push({bindingId:`binding-${index}`,slotId:`slot-${index}`,pointId:pid(index)});}equipment.equipment.push(device);return {...r,equipmentId:device.equipmentId,notApplicable:['voltage','current','activePower','reactivePower'],bindings:Object.fromEntries(['isolator','lv1','lv2','out1','out2'].map((role,j)=>[role,binding(i*8+j)]))};});
 assert.deepEqual(validateDirectory(equipment),[]);
 const existing=await (await context.request.get(`${origin}/api/v1/equipment/draft?projectId=default-project&revisionId=loop-revision`)).json();
 const eq=await context.request.put(`${origin}/api/v1/equipment/draft`,{headers,data:{schemaVersion:1,projectId:'default-project',revisionId:'loop-revision',operationId:'collector-equipment',expectedRevisionRowVersion:String(revision),expectedDirectoryRowVersion:existing.rowVersion,directory:equipment}});assert.equal(eq.status(),200,await eq.text());revision=BigInt((await eq.json()).revisionRowVersion);
 const scene=generateCollectorPack({projectId:'default-project',prefix:'collector',stationName:station.name,source:'configured',rows}).scenes[0];
 for(let i=0;i<32;i++){const d=scene.collector.devices[i],anchor=scene.elements.find(e=>e.id===d.anchorId);for(let j=5;j<8;j++){const e={...createElement('indicator',anchor.x+76,anchor.y+(j-5)*25),id:`extra-${i}-${j}`,width:18,height:18,groupId:d.groupId,binding:binding(i*8+j)};scene.elements.push(e);}}
 for(let j=0;j<32;j++){const d=scene.collector.devices[0],e={...createElement('text',0,0),id:`detail-${j}`,groupId:d.groupId,binding:binding(256+j),bindingSlot:{key:`detail-${j}`,label:`独立详情${j}`,property:'state',unit:'',decimals:0}};scene.elements.push(e);d.detailElementIds.push(e.id);scene.collector.requiredElementIds.push(e.id);}
 const batch=await context.request.post(`${origin}/api/v1/screens/batch`,{headers,data:{schemaVersion:1,projectId:'default-project',revisionId:'loop-revision',operationId:'collector-screen',expectedRevisionRowVersion:String(revision),screens:[{scene,expectedScreenRowVersion:'0'}]}});assert.equal(batch.status(),200,await batch.text());evidence.saveReceipt=await batch.json();save();
 // Reproduce a committed response lost before the browser cleared its intent.
 const recoveryKey=`powercomm.screenBatch.v1:${login.user.userId}:default-project:loop-revision`;
 const recoveryIntent={schemaVersion:1,projectId:'default-project',revisionId:'loop-revision',operationId:'collector-screen',sha256:require('node:crypto').createHash('sha256').update(JSON.stringify(scene)).digest('hex'),screens:[{screenId:'collector-1',expectedScreenRowVersion:'0'}]};
 await page.evaluate(({key,intent})=>localStorage.setItem(key,JSON.stringify(intent)),{key:recoveryKey,intent:recoveryIntent});
 let repeatedBatch=0;const watch=request=>{if(request.method()==='POST'&&request.url().includes('/api/v1/screens/batch'))repeatedBatch++;};page.on('request',watch);
 await page.reload();const recover=page.getByRole('button',{name:'核查原保存操作',exact:true});await recover.waitFor();await recover.click();await until(()=>page.evaluate(key=>localStorage.getItem(key),recoveryKey),v=>v===null,'original batch receipt unlock');page.off('request',watch);assert.equal(repeatedBatch,0);evidence.originalOperationRecoveredAfterReload=true;save();
 await control('capacity-start',{seconds:2,hz:1});await until(()=>control('capacity-status'),s=>!s.running&&s.pending===0,'seed source',15000);
 await page.reload();await showPublication();await page.locator('#publication-create-id').fill('collector-publication');await page.locator('#publication-create-revision').fill('loop-revision');await page.locator('#publication-create-node').fill('loop-node');
 await clickApi('#draft-prepare-check','/api/v1/draft-artifacts','GET');await clickApi('#draft-prepare-save','/api/v1/draft-artifacts','POST',[200,201]);await clickApi('#publication-source-button','/api/v1/publication-sources','GET');await clickApi('#publication-create-button','/api/v1/activation-tasks','POST',[201]);await clickApi('#publication-dispatch-button','/api/v1/publication-tasks/dispatch','POST',[202]);await until(()=>readPublication('collector-publication'),s=>s==='completed','collector publication',60000);await until(()=>readPoint(pid(287)),s=>s.availability==='current','all point snapshot',30000);
 const openCollector=async tab=>{
  await until(async()=>{if(await tab.getByLabel('集电线路运行监视').isVisible())return true;
   const button=tab.locator('#ops-tab-screen');if(await button.isVisible()&&await button.isEnabled())await button.click();
   const selection=tab.getByLabel('已发布画面',{exact:true});if(await selection.isVisible()&&await selection.isEnabled()&&await selection.locator('option[value="collector-1"]').count())await selection.selectOption('collector-1');
   return false;},Boolean,'published collector view',30000);
  const t=Date.now();await tab.getByRole('button',{name:'A01',exact:true}).click();await until(()=>tab.locator('.collector-reading [data-invalid="false"]').count(),n=>n>=32,'device detail snapshot');return Date.now()-t;
 };
 await page.reload();await enterRestoredWorkspace('/ops');const clients=[page],firstSnapshots=[await openCollector(page)];
 for(let i=1;i<10;i++){const tab=await context.newPage();await tab.goto(`${origin}/ops`);firstSnapshots.push(await openCollector(tab));clients.push(tab);}
 // Keep the inspector's response-body archive separate from application memory.
 // This opt-in diagnostic uses the new test browser's existing private pipe only.
 // A second CDP session would not change Playwright's primary inspector archive.
 if(process.env.POWERCOMMSCADA_COLLECTOR_BOUNDED_INSPECTOR==='1'){
  for(const tab of clients){const client=tab._connection.toImpl(tab).delegate._mainFrameSession._client;
   await client.send('Network.enable',{maxTotalBufferSize:1024*1024,maxResourceBufferSize:512*1024});
  }
  evidence.inspectorResponseArchive={maxTotalBufferSize:1024*1024,maxResourceBufferSize:512*1024,scope:'Playwright primary inspector session; application HTTP/WS unchanged'};
 }
 evidence.firstSnapshotsMs=firstSnapshots;assert.ok([...firstSnapshots].sort((a,b)=>a-b)[Math.ceil(firstSnapshots.length*.95)-1]<=3000,'first valid snapshot p95');
 const collectRetainedHeap=async label=>{
  const measurements=[];
  for(const tab of clients){const cdp=await context.newCDPSession(tab);try{
   const attempts=[];for(let attempt=0;attempt<3;attempt++){await cdp.send('HeapProfiler.collectGarbage');attempts.push({heap:await cdp.send('Runtime.getHeapUsage'),dom:await cdp.send('Memory.getDOMCounters')});}
   attempts.sort((a,b)=>a.heap.usedSize-b.heap.usedSize);measurements.push({...attempts[0],attempts});
  }finally{await cdp.detach();}}
  (evidence.retainedHeap||=[]).push({label,at:new Date().toISOString(),measurements,browserResident:browserResident()});save();
  if(process.env.POWERCOMMSCADA_COLLECTOR_HEAP_DUMP==='1'&&['before-load','after-load'].includes(label)){
   const cdp=await context.newCDPSession(clients[0]);const chunks=[];
   try{cdp.on('HeapProfiler.addHeapSnapshotChunk',event=>chunks.push(event.chunk));await cdp.send('HeapProfiler.takeHeapSnapshot',{reportProgress:false});fs.writeFileSync(path.join(directory,`${label}.heapsnapshot`),chunks.join(''),{mode:0o600});}finally{await cdp.detach();}
  }

 };
 await collectRetainedHeap('before-load');
 await page.setViewportSize({width:1920,height:1080});await page.screenshot({path:path.join(directory,'real-1920.png')});await page.setViewportSize({width:1280,height:720});await page.screenshot({path:path.join(directory,'real-1280.png')});await page.setViewportSize({width:1920,height:1080});
 for(const tab of clients)await tab.evaluate(()=>{const values=[];let last='';const observer=new MutationObserver(()=>{const text=document.querySelector('.collector-device-detail .collector-reading')?.textContent||'';const m=text.match(/接收时间(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d{9}) UTC/);if(!m||m[1]===last)return;last=m[1];const received=Date.parse(m[1].replace(' ','T').slice(0,23)+'Z');if(received<window.collectorEvidence.phaseStart)return;values.push({latency:Date.now()-received,hz:window.collectorEvidence.hz});if(values.length>20000)values.shift();});observer.observe(document.querySelector('.collector-device-detail'),{subtree:true,childList:true,characterData:true});window.collectorEvidence={values,observer,phaseStart:Date.now(),hz:1};});
 try{for(const [hz,duration] of [[1,Math.max(1,seconds-Math.min(120,Math.floor(seconds/5)))],[10,Math.min(120,Math.floor(seconds/5))]]){if(!duration)continue;for(const tab of clients)await tab.evaluate(hz=>{window.collectorEvidence.hz=hz;window.collectorEvidence.phaseStart=Date.now();},hz);await control('capacity-start',{seconds:duration,hz});let n=0,nextHeapAt=300000;for(;;){await delay(1000);const source=await control('capacity-status');assert.equal(source.rejected,'0');assert.equal(source.errors,'0');if(source.elapsedMs>=nextHeapAt){await collectRetainedHeap(`${hz}Hz-${source.elapsedMs}ms`);nextHeapAt+=300000;}if(n++%10===0){const resources=await control('collector-runtime-status');const browserHeap=await Promise.all(clients.map(tab=>tab.evaluate(()=>performance.memory?.usedJSHeapSize||null)));evidence.samples.push({at:new Date().toISOString(),hz,resources,browserHeap,browserResident:browserResident()});assert.ok(BigInt(resources.observations.pendingSequenceSpan)<65536n,'observation backlog remains within configured retention');await until(async()=>{try{return (await context.request.get(`${origin}/api/v1/auth/me`,{timeout:5000})).status()===200;}catch{return false;}},Boolean,'read-only session keepalive retry',15000);save();console.log(`Collector ${hz}Hz ${source.elapsedMs}/${duration*1000} ms`);}if(!source.running&&source.pending===0){evidence.phases.push(source);break;}}}
  await until(()=>control('collector-runtime-status'),r=>r.observations.pendingSequenceSpan==='0','source observation backlog drains',60000);
  evidence.browser=[];for(const tab of clients){const values=await tab.evaluate(()=>{window.collectorEvidence.observer.disconnect();return window.collectorEvidence.values;});const phases=[1,10].map(hz=>{const samples=values.filter(v=>v.hz===hz).map(v=>v.latency).sort((a,b)=>a-b);return {hz,samples:samples.length,p95:samples[Math.ceil(samples.length*.95)-1],max:samples.at(-1)};});evidence.browser.push(phases);}save();
  for(const phases of evidence.browser){assert.ok(phases[0].samples>=seconds*.4,'render samples must cover steady measurement');assert.ok(phases[0].p95<=1000,`steady display p95=${phases[0].p95}`);}
  await collectRetainedHeap('after-load');
  const baseline=evidence.retainedHeap[0].measurements;
  for(const measurement of evidence.retainedHeap.slice(1))for(let i=0;i<clients.length;i++){
   assert.ok(measurement.measurements[i].heap.usedSize-baseline[i].heap.usedSize<=8*1024*1024,`retained heap growth exceeds 8MiB for client ${i}`);
   assert.ok(measurement.measurements[i].dom.nodes-baseline[i].dom.nodes<=100,`DOM nodes grow for client ${i}`);
  }
  evidence.complete=true;save();console.log('PASS collector 288-point real chain');
 }catch(e){evidence.failure=String(e.stack).split('Call log:')[0];save();throw e;}
};
