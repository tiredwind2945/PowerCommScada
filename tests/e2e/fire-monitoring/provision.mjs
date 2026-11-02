// Authorized engineering APIs against the private runner, never business SQL.
import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import {createHash,randomUUID} from 'node:crypto';
import {createSetupClient,emptySetup,newSource} from '../../../web/features/project/setup-client.mjs';
import {createEngineeringWorkflow} from '../../../web/features/project/workflow.mjs';
import {createEquipmentClient} from '../../../web/features/equipment/client.mjs';
import {createAlarmClient} from '../../../web/features/alarms/client.mjs';
import {createMonitoring} from '../../../web/features/auxiliary/monitoring.mjs';
import {validateDirectory} from '../../../web/features/equipment/model.mjs';
import {pointCsv} from '../auxiliary-demo/catalog.mjs';
import {openTrial,until,writeEvidence} from './session.mjs';
const root=path.resolve(process.argv[2]),session=await openTrial(root,{bootstrap:true});
const {manifest,api,fetcher,csrfToken}=session,{projectId,nodeId}=manifest,revisionId='fire-monitor-readonly-v1';
const context={projectId,revisionId,csrfToken},equipment=createEquipmentClient(context,fetcher);
const current=async()=>(await api('/api/v1/projects?limit=20')).projects.find(p=>p.projectId===projectId);
try{
  if((await current()).activeRevisionId){
    assert.equal((await current()).activeRevisionId,revisionId);
    const saved=JSON.parse(fs.readFileSync(path.join(root,'provisioned.json')));
    assert.equal(saved.points,117);assert.equal(saved.controlTargets,0);
  }else{
    console.log('Generating 117 reference fire inputs in the private engineering draft…');
    const setupClient=createSetupClient({projectId,csrfToken,fetchImpl:fetcher});
    // Do not retry uncertain prior provisioning under a new operation.
    await setupClient.initialize({revisionId,expectedProjectRowVersion:(await current()).rowVersion,name:manifest.name,scheme:'auxiliary'});
    let state=await setupClient.read(revisionId);
    const channel=manifest.channels[0],bytes=Buffer.from(pointCsv(manifest.points));
    const source=Object.assign(newSource(),{channelId:channel.channelId,name:'消防 IEC104 只读采集（本机模拟）',nodeId,remoteAddress:'127.0.0.1',port:channel.port,commonAddress:1,stationCode:'HA-FIRE-SIM',stationName:manifest.name,category:'fire',vendor:'PowerComm IEC104 隔离模拟器'});
    source.files=[{fileId:'fire-reference',name:'消防参考遥信.csv',format:'csv',contentBase64:bytes.toString('base64'),sha256:createHash('sha256').update(bytes).digest('hex'),sheetName:'',headerRow:1,mapping:{},defaults:{}}];
    const setup=emptySetup(projectId);setup.sources=[source];
    const fields=()=>({revisionId,expectedRevisionRowVersion:state.revisionRowVersion,expectedSetupRowVersion:state.setupRowVersion});
    await setupClient.save({...fields(),setup});state=await setupClient.read(revisionId);
    const plan=await setupClient.plan(fields());assert.equal(plan.ready,true,JSON.stringify(plan.issues));
    await setupClient.generate({...fields(),planSha256:plan.planSha256,planToken:plan.planToken,planCreatedAtUtc:plan.planCreatedAtUtc});
    const points=[];let afterPointId='';
    do{
      const page=await api('/api/v1/draft-points/list?'+new URLSearchParams({projectId,revisionId,limit:'50',...(afterPointId?{afterPointId}:{})}));
      for(const point of page.points){const source=manifest.points.find(p=>point.iec104Inputs.length===1&&p.ioa===point.iec104Inputs[0].ioa&&p.channelId===point.iec104Inputs[0].channelId);assert.ok(source);points.push({...source,...point});}
      afterPointId=page.nextAfterPointId;
    }while(afterPointId);
    assert.equal(points.length,117);assert.equal(new Set(points.map(p=>p.sourcePointId)).size,117);
    const draft=await equipment.draft(),directory=draft.directory;
    assert.equal(directory.equipment.length,117);
    directory.auxiliaryPresentation={schemaVersion:1,enabledModules:['fire']};
    directory.areas=[{areaId:'simulation-zone',stationId:directory.stations[0].stationId,parentAreaId:'',type:'general',name:manifest.simulation.zoneName,code:'SIM',description:'测试显式分区，不来源于现场点表',sortOrder:0}];
    const controller=directory.equipment.find(e=>e.code==='fire-104:rtu-118');assert.ok(controller);
    for(const e of directory.equipment){
      const p=points.find(p=>e.code==='fire-104:'+p.equipmentCode);assert.ok(p);
      const binding=e.pointBindings.find(b=>b.pointId===p.pointId);assert.ok(binding);
      const slot=e.slots.find(s=>s.slotId===binding.slotId);assert.ok(slot);
      slot.required=false;
      e.auxiliaryMonitoring={...createMonitoring(p.role==='online'?'fireController':'fireDevice'),signals:[{role:p.role,slotId:slot.slotId,activeValue:p.activeValue}]};
      if(e!==controller)Object.assign(e.auxiliaryMonitoring,{controllerEquipmentId:controller.equipmentId,circuit:manifest.simulation.circuit,zoneAreaId:'simulation-zone'});
      e.configurationStatus='ready';e.areaId='simulation-zone';
      e.description=`仅监视；原表遥信行 ${p.sourceRow} / RTU ${p.sourceRtu}。104 地址、类型、极性与拓扑为隔离模拟配置，现场待确认。`;
    }
    assert.deepEqual(validateDirectory(directory),[]);
    let revisionRowVersion=(await equipment.save(directory,draft.rowVersion,draft.revisionRowVersion,'fire-directory-'+randomUUID())).revisionRowVersion;
    for(const p of points){
      const saved=await api('/api/v1/draft-points',{schemaVersion:'1',projectId,revisionId,pointId:p.pointId,type:p.type,name:p.name,unit:p.unit,iec104Inputs:p.iec104Inputs,expectedRevisionRowVersion:revisionRowVersion,expectedPointRowVersion:p.rowVersion,historyPolicy:{schemaVersion:1,onValueChange:true,onQualityChange:true,periodicMillis:null,maximumGapMillis:null,floatDeadband:0,inputSource:'events'}},'PUT');
      Object.assign(p,{historyPolicy:saved.historyPolicy,rowVersion:saved.rowVersion});revisionRowVersion=(BigInt(revisionRowVersion)+1n).toString();
    }
    const alarms=createAlarmClient(context,fetcher);let alarmCount=0;
    for(const p of points.filter(p=>p.role!=='feedback')){
      const rule={schemaVersion:1,projectId,nodeId,ruleId:'fire-'+p.sourcePointId,ruleVersion:'v1',configRevision:revisionId,pointId:p.pointId,bindingId:p.iec104Inputs[0].bindingId,channelId:p.channelId,kind:'booleanEquals',booleanValue:p.role==='online'?false:true,doublePointValue:'on',threshold:0,hysteresis:0,activationDelayMillis:0,recoveryDelayMillis:0};
      revisionRowVersion=(await alarms.save(rule,true,'0',revisionRowVersion)).revisionRowVersion;alarmCount++;
    }
    assert.equal(alarmCount,96);
    // No control API write, target, simulation journal or protocol journal.
    const flow=createEngineeringWorkflow({projectId,csrfToken,fetchImpl:fetcher}),targets=await flow.targets(revisionId),project=await current();
    const review=await flow.prepare({revisionId,nodeId,channels:targets.channels,revisionRowVersion:targets.revisionRowVersion,projectStatus:project.status,expectedActiveRevisionId:project.activeRevisionId});
    console.log('Publishing read-only configuration to independent Forward…');await flow.dispatch(review);
    const task=await until(()=>flow.query(review.task),task=>{if(['failed','rejected','actual_unknown'].includes(task.status))throw Error('Publication '+task.status);return task.status==='completed';},60000);
    const exports=path.join(root,'engineering');fs.mkdirSync(exports,{recursive:true});
    writeEvidence(exports,'point-table.json',points);writeEvidence(exports,'equipment.json',(await equipment.published()).directory);
    writeEvidence(root,'provisioned.json',{revisionId,points:points.length,devices:directory.equipment.length,channels:1,alarms:alarmCount,controlTargets:0,publicationId:task.publicationId,publicationStatus:task.status,source:manifest.source,purpose:'simulation'});
  }
  const points=JSON.parse(fs.readFileSync(path.join(root,'engineering/point-table.json')));
  for(const p of points){
    await until(async()=>{const response=await fetcher('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId,pointId:p.pointId}));if(response.status===404)return null;assert.equal(response.status,200);return response.json();},value=>value?.availability==='current'&&value.configRevision===revisionId&&value.point.value.kind==='singlePoint'&&Date.now()/1000-Number(value.point.receivedTime.seconds)<30);
  }
  writeEvidence(root,'verified.json',{...JSON.parse(fs.readFileSync(path.join(root,'provisioned.json'))),verifiedAt:new Date().toISOString(),currentPoints:points.length});
  console.log('Verified 117/117 current fire IEC104 inputs; control disabled.');
}finally{await session.logout();}
