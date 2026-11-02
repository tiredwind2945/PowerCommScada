// Uses the existing authorized engineering APIs, never business SQL.
import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import {createHash,randomUUID} from 'node:crypto';
import {createSetupClient,emptySetup,newSource} from '../../../web/features/project/setup-client.mjs';
import {createEngineeringWorkflow} from '../../../web/features/project/workflow.mjs';
import {createEquipmentClient} from '../../../web/features/equipment/client.mjs';
import {createScadaChannelClient} from '../../../web/features/channels/scada-client.mjs';
import {createAlarmClient} from '../../../web/features/alarms/client.mjs';
import {createDataClient} from '../../../web/features/data/client.mjs';
import {previewMonitoringImport,applyMonitoringImport} from '../../../web/features/auxiliary/monitoring-import.mjs';
import {monitoringDirectoryChecks} from '../../../web/features/auxiliary/monitoring-checks.mjs';
import {validateDirectory} from '../../../web/features/equipment/model.mjs';
import {catalog,pointCsv,monitoringManifest,mergeGeneratedPoint,revisionId as baseRevisionId} from './catalog.mjs';
import {openTrial,until,writeEvidence,publishedFixture,requireInitialHistorySeed} from './session.mjs';
const root=path.resolve(process.argv[2]),session=await openTrial(root,{bootstrap:true});
const {manifest,api,fetcher,csrfToken}=session,{projectId,nodeId}=manifest;
let revisionId=baseRevisionId;
const context={projectId,revisionId,csrfToken},equipment=createEquipmentClient(context,fetcher);
const current=async()=>(await api('/api/v1/projects?limit=20')).projects.find(p=>p.projectId===projectId);
const exports=path.join(root,'engineering');fs.mkdirSync(exports,{recursive:true});
try{
  const active=(await current()).activeRevisionId;
  if(active){
    const saved=publishedFixture(root,active);revisionId=active;
    assert.equal(saved.points,38);assert.equal(saved.devices,9);assert.equal(saved.alarms,17);assert.equal(saved.controlTargets,0);
    const directory=(await equipment.published()).directory;
    assert.equal(directory.equipment.length,9);assert.equal(directory.equipment.flatMap(e=>e.pointBindings).length,38);
    const records=(await createAlarmClient({projectId,csrfToken},fetcher).states()).states;assert.equal(records.length,17);assert.ok(records.every(item=>item.rule.configRevision===revisionId));
  }else{
    // A previous partial mutation is not retried under a new operation ID.
    // Keep the phase and exact equipment save ID for manual investigation.
    const guard=path.join(root,'provision-progress.json');
    fs.writeFileSync(guard,JSON.stringify({schemaVersion:1,revisionId,phase:'initializing',startedAt:new Date().toISOString()})+'\n',{flag:'wx',mode:0o600});
    const progress=(phase,fields={})=>writeEvidence(root,'provision-progress.json',{schemaVersion:1,revisionId,phase,...fields});
    const setupClient=createSetupClient({projectId,csrfToken,fetchImpl:fetcher});
    await setupClient.initialize({revisionId,expectedProjectRowVersion:(await current()).rowVersion,name:manifest.name,scheme:'auxiliary'});
    let state=await setupClient.read(revisionId);
    const setup=emptySetup(projectId);
    setup.sources=manifest.channels.map(channel=>{
      const points=manifest.points.filter(p=>p.channelId===channel.channelId),bytes=Buffer.from(pointCsv(points));
      fs.writeFileSync(path.join(exports,channel.channelId+'.csv'),bytes,{mode:0o600});
      return Object.assign(newSource(),{channelId:channel.channelId,name:`${manifest.modules[channel.module]} IEC104 只读采集（本机模拟）`,nodeId,remoteAddress:'127.0.0.1',port:channel.port,commonAddress:1,stationCode:'SPEC-SIM',stationName:manifest.name,category:channel.module,vendor:'PowerComm IEC104 隔离模拟器',files:[{fileId:channel.channelId+'-reference',name:channel.channelId+'.csv',format:'csv',contentBase64:bytes.toString('base64'),sha256:createHash('sha256').update(bytes).digest('hex'),sheetName:'',headerRow:1,mapping:{},defaults:{}}]});
    });
    const fields=()=>({revisionId,expectedRevisionRowVersion:state.revisionRowVersion,expectedSetupRowVersion:state.setupRowVersion});
    progress('saving-engineering-setup');await setupClient.save({...fields(),setup});state=await setupClient.read(revisionId);
    const plan=await setupClient.plan(fields());assert.equal(plan.ready,true,JSON.stringify(plan.issues));
    progress('generating-engineering');await setupClient.generate({...fields(),planSha256:plan.planSha256,planToken:plan.planToken,planCreatedAtUtc:plan.planCreatedAtUtc});
    const points=[];let afterPointId='';
    do{
      const page=await api('/api/v1/draft-points/list?'+new URLSearchParams({projectId,revisionId,limit:'50',...(afterPointId?{afterPointId}:{})}));
      for(const point of page.points){const source=manifest.points.find(p=>point.iec104Inputs.length===1&&p.ioa===point.iec104Inputs[0].ioa&&p.channelId===point.iec104Inputs[0].channelId);assert.ok(source,'Unexpected generated source');points.push(mergeGeneratedPoint(source,point));}
      afterPointId=page.nextAfterPointId;
    }while(afterPointId);
    assert.equal(points.length,38);assert.equal(new Set(points.map(p=>p.sourcePointId)).size,38);
    const draft=await equipment.draft(),directory=draft.directory;assert.equal(directory.equipment.length,9);
    directory.auxiliaryPresentation={schemaVersion:1,enabledModules:['security','monitoring','power']};
    directory.areas=manifest.zones.map((zone,index)=>({...zone,stationId:directory.stations[0].stationId,parentAreaId:'',type:'general',description:'仅隔离模拟防区，现场待确认',sortOrder:index}));
    for(const device of directory.equipment){
      const source=manifest.devices.find(s=>points.some(p=>p.deviceId===s.id&&device.code===`${p.channelId}:${p.equipmentCode}`));assert.ok(source);
      device.areaId=source.zoneAreaId||'';
      device.description='只读隔离验收；地址、极性、单位、阈值为模拟配置，现场待确认。';
      for(const slot of device.slots)slot.required=false;
    }
    const channels=(await createScadaChannelClient(context,fetcher).list(revisionId)).channels;
    const evidence={projectId,revisionId,revisionRowVersion:draft.revisionRowVersion,directoryRowVersion:draft.rowVersion,points:points.map(p=>({id:p.pointId,type:p.type,unit:p.unit,name:p.name,inputs:p.iec104Inputs})),channels,pointsComplete:true,channelsComplete:true};
    const input=monitoringManifest(directory,points,catalog()),text=JSON.stringify(input,null,2);
    const candidate=previewMonitoringImport(text,directory,evidence),pending=applyMonitoringImport(candidate,directory,evidence);
    assert.ok(pending.equipment.every(e=>e.configurationStatus==='pending'));
    const checks=monitoringDirectoryChecks(pending,evidence);assert.equal(checks.length,9);assert.ok(checks.every(c=>c.status==='checked'),JSON.stringify(checks));
    writeEvidence(exports,'monitoring-import.json',input);writeEvidence(exports,'monitoring-checks.json',checks);writeEvidence(exports,'monitoring-pending.json',pending);
    for(const device of pending.equipment)device.configurationStatus='ready';assert.deepEqual(validateDirectory(pending),[]);
    const operationId='spec-directory-'+randomUUID();progress('saving-monitoring-directory',{operationId});
    let revisionRowVersion=(await equipment.save(pending,draft.rowVersion,draft.revisionRowVersion,operationId)).revisionRowVersion;
    const savedDirectory=await equipment.draft();assert.deepEqual(savedDirectory.directory,pending);
    // A second generation must retain both assigned identities and explicit semantics.
    state=await setupClient.read(revisionId);const secondPlan=await setupClient.plan(fields());assert.equal(secondPlan.ready,true,JSON.stringify(secondPlan.issues));
    progress('regenerating-for-identity-check');await setupClient.generate({...fields(),planSha256:secondPlan.planSha256,planToken:secondPlan.planToken,planCreatedAtUtc:secondPlan.planCreatedAtUtc});
    const regenerated=await equipment.draft();assert.deepEqual(regenerated.directory,pending);revisionRowVersion=regenerated.revisionRowVersion;
    const refreshed=(await equipment.points()).points;assert.equal(refreshed.length,38);
    for(const p of points){const current=refreshed.find(v=>v.id===p.pointId);assert.ok(current);assert.deepEqual(current.inputs,p.iec104Inputs);p.rowVersion=current.rowVersion;}
    progress('saving-history-policies');
    for(const p of points){
      const source=manifest.points.find(source=>source.sourcePointId===p.sourcePointId);assert.ok(source?.historyPolicy);assert.deepEqual(p.historyPolicy,source.historyPolicy);
      const saved=await api('/api/v1/draft-points',{schemaVersion:'1',projectId,revisionId,pointId:p.pointId,type:p.type,name:p.name,unit:p.unit,iec104Inputs:p.iec104Inputs,expectedRevisionRowVersion:revisionRowVersion,expectedPointRowVersion:p.rowVersion,historyPolicy:source.historyPolicy},'PUT');
      assert.deepEqual(saved.historyPolicy,source.historyPolicy,'Saved history policy differs from the frozen nonempty source policy');
      Object.assign(p,{historyPolicy:saved.historyPolicy,rowVersion:saved.rowVersion});revisionRowVersion=(BigInt(revisionRowVersion)+1n).toString();
    }
    const persistedPolicyPoints=(await equipment.points()).points;assert.equal(persistedPolicyPoints.length,38);
    for(const source of manifest.points){
      const point=points.find(p=>p.sourcePointId===source.sourcePointId),persisted=persistedPolicyPoints.find(p=>p.id===point.pointId);
      assert.ok(persisted);assert.deepEqual(persisted.historyPolicy,source.historyPolicy,'Read-back draft policy differs from the frozen source after PUT');
    }
    writeEvidence(exports,'history-policies-readback.json',persistedPolicyPoints);
    progress('saving-alarm-rules');const alarms=createAlarmClient(context,fetcher);let alarmCount=0;
    for(const p of points.filter(p=>p.alarm)){
      const rule={schemaVersion:1,projectId,nodeId,ruleId:'spec-'+p.sourcePointId,ruleVersion:'v1',configRevision:revisionId,pointId:p.pointId,bindingId:p.iec104Inputs[0].bindingId,channelId:p.channelId,kind:p.alarm.kind,booleanValue:p.type==='single_point'?p.activeValue:false,doublePointValue:'on',threshold:p.alarm.threshold,hysteresis:p.alarm.hysteresis||0,activationDelayMillis:0,recoveryDelayMillis:0};
      revisionRowVersion=(await alarms.save(rule,true,'0',revisionRowVersion)).revisionRowVersion;alarmCount++;
    }
    assert.equal(alarmCount,17);
    // Publishing is a separate currently-authorized operation after draft checks.
    const flow=createEngineeringWorkflow({projectId,csrfToken,fetchImpl:fetcher}),targets=await flow.targets(revisionId),project=await current();
    assert.equal(targets.channels.length,3);
    const review=await flow.prepare({revisionId,nodeId,channels:targets.channels,revisionRowVersion:targets.revisionRowVersion,projectStatus:project.status,expectedActiveRevisionId:project.activeRevisionId});
    progress('dispatching-publication',{task:review.task});await flow.dispatch(review);
    const task=await until(()=>flow.query(review.task),task=>{if(['failed','rejected','actual_unknown'].includes(task.status))throw Error('Publication '+task.status);return task.status==='completed';},60000);
    writeEvidence(exports,'point-table.json',points);writeEvidence(exports,'equipment.json',(await equipment.published()).directory);
    writeEvidence(root,'provisioned.json',{schemaVersion:1,revisionId,points:38,devices:9,channels:3,booleanPoints:19,analogPoints:19,alarms:alarmCount,controlTargets:0,publicationId:task.publicationId,publicationStatus:task.status,source:manifest.source,purpose:'simulation',readOnly:true,regenerationPreservedIdentities:true,monitoringImportPassed:true});
    progress('configuration-published',{publicationId:task.publicationId,historyObservationsVerified:false});
  }
  const points=JSON.parse(fs.readFileSync(path.join(exports,'point-table.json')));
  const priorSeedFile=path.join(root,'initial-history-seed.json');
  if(fs.existsSync(priorSeedFile)){
    const priorSeed=JSON.parse(fs.readFileSync(priorSeedFile));
    assert.equal(priorSeed.schemaVersion,1);assert.equal(priorSeed.phase,'completed','An incomplete initial history seed requires investigation even when some records now exist');
  }
  const history=createDataClient({projectId,purpose:'history'},fetcher);
  async function readHistoryCatalog(){
    const rows=[];let afterHistoryPointId='';
    do{const page=await history.points({projectId,limit:32,...(afterHistoryPointId?{afterPointId:afterHistoryPointId}:{})});assert.equal(page.activeRevisionId,revisionId);rows.push(...page.points);afterHistoryPointId=page.nextAfterPointId;}while(afterHistoryPointId);
    assert.equal(rows.length,38);return rows;
  }
  const historyComplete=rows=>points.every(p=>{
    const metadata=rows.find(point=>point.pointId===p.pointId);assert.ok(metadata?.canReadHistory);
    assert.ok(metadata.historySources.every(source=>source===(p.type==='single_point'?'events':'realtime')),'Unexpected persisted historical input source');
    return metadata.historySources.length===1;
  });
  const latest=async p=>{const response=await fetcher('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId,pointId:p.pointId}));if(response.status===404)return null;assert.equal(response.status,200);return response.json();};
  const waitValue=async(p,value)=>until(()=>latest(p),state=>state?.availability==='current'&&state.configRevision===revisionId&&state.point.quality.validity==='good'&&state.point.value.kind===(p.type==='single_point'?'singlePoint':'float64')&&state.point.value.value===value&&Date.now()/1000-Number(state.point.receivedTime.seconds)<30,60000);
  let historyCatalog=await readHistoryCatalog();
  if(!historyComplete(historyCatalog)){
    // historySources describes actual retained records, not policy. A first
    // snapshot alone creates no SOE. Seed explicit isolated telemetry once,
    // before any acceptance evidence; never hide history loss after restart.
    requireInitialHistorySeed(root);
    const seedFile=path.join(root,'initial-history-seed.json');
    fs.writeFileSync(seedFile,JSON.stringify({schemaVersion:1,revisionId,phase:'planned',purpose:'simulation',startedAt:new Date().toISOString()})+'\n',{flag:'wx',mode:0o600});
    let seedRecord=JSON.parse(fs.readFileSync(seedFile));
    const seedPhase=(phase,fields={})=>{seedRecord={...seedRecord,phase,...fields};writeEvidence(root,'initial-history-seed.json',seedRecord);};
    try{
      const baseline=[];for(const p of points)baseline.push({sourcePointId:p.sourcePointId,state:await waitValue(p,p.value)});
      seedPhase('alternate',{baseline});
      writeEvidence(root,'scenario.json',{mode:'normal',overrides:Object.fromEntries(points.map(p=>[p.sourcePointId,p.alternateValue]))});
      const alternate=[];for(const p of points)alternate.push({sourcePointId:p.sourcePointId,state:await waitValue(p,p.alternateValue)});
      seedPhase('normal',{baseline,alternate});writeEvidence(root,'scenario.json',{mode:'normal',overrides:{}});
      const normal=[];for(const p of points)normal.push({sourcePointId:p.sourcePointId,state:await waitValue(p,p.value)});
      historyCatalog=await until(readHistoryCatalog,historyComplete,60000);
      seedPhase('completed',{baseline,alternate,normal,points:38,events:19,realtime:19,completedAt:new Date().toISOString()});
    }catch(error){
      writeEvidence(root,'scenario.json',{mode:'normal',overrides:{}});
      seedPhase('uncertain',{reason:'Initial telemetry/history verification did not finish; investigate this marker before any new seed'});throw error;
    }
  }
  assert.ok(historyComplete(historyCatalog));let eventPolicies=0,realtimePolicies=0;
  for(const p of points){
    const source=manifest.points.find(source=>source.sourcePointId===p.sourcePointId);assert.ok(source?.historyPolicy);assert.deepEqual(p.historyPolicy,source.historyPolicy);
    const metadata=historyCatalog.find(point=>point.pointId===p.pointId);assert.ok(metadata?.canReadHistory);assert.deepEqual(metadata.historySources,[source.historyPolicy.inputSource]);
    if(source.historyPolicy.inputSource==='events')eventPolicies++;else realtimePolicies++;
  }
  assert.equal(eventPolicies,19);assert.equal(realtimePolicies,19);
  for(const p of points)await waitValue(p,p.value);
  const provisioned=JSON.parse(fs.readFileSync(path.join(root,'provisioned.json')));
  writeEvidence(root,'verified.json',{...provisioned,verifiedAt:new Date().toISOString(),currentPoints:38,retainedEventSources:19,retainedRealtimeSources:19});
  writeEvidence(root,'provision-progress.json',{schemaVersion:1,revisionId,phase:'completed',publicationId:provisioned.publicationId,historyObservationsVerified:true});
  console.log('Verified 38/38 current specialized IEC104 inputs; all four control switches disabled.');
}finally{await session.logout();}
