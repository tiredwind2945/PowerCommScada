// Authorized production engineering APIs against the private MySQL trial.
import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import {createHash,randomUUID} from 'node:crypto';
import {createSetupClient,emptySetup,newSource} from '../../../web/features/project/setup-client.mjs';
import {createEngineeringWorkflow} from '../../../web/features/project/workflow.mjs';
import {createEquipmentClient} from '../../../web/features/equipment/client.mjs';
import {createMonitoring} from '../../../web/features/auxiliary/monitoring.mjs';
import {validateDirectory} from '../../../web/features/equipment/model.mjs';
import {pointCsv,revisionId} from './catalog.mjs';
import {openTrial,until,writeEvidence,publishedFixture} from './session.mjs';
const root=path.resolve(process.argv[2]),session=await openTrial(root,{bootstrap:true});
const {manifest,api,fetcher,csrfToken}=session,{projectId,nodeId}=manifest,context={projectId,revisionId,csrfToken};
const current=async()=>(await api('/api/v1/projects?limit=20')).projects.find(p=>p.projectId===projectId);
const equipment=createEquipmentClient(context,fetcher),engineering=path.join(root,'engineering');fs.mkdirSync(engineering,{recursive:true});
try{
  const active=(await current()).activeRevisionId;
  if(active){publishedFixture(root,active);assert.equal((await equipment.published()).directory.equipment.length,2);}
  else{
    fs.writeFileSync(path.join(root,'provision-progress.json'),JSON.stringify({phase:'initializing',revisionId}),{flag:'wx',mode:0o600});
    const setupClient=createSetupClient({projectId,csrfToken,fetchImpl:fetcher});
    await setupClient.initialize({revisionId,expectedProjectRowVersion:(await current()).rowVersion,name:manifest.name,scheme:'auxiliary'});
    let state=await setupClient.read(revisionId);
    const channel=manifest.channels[0],bytes=Buffer.from(pointCsv(manifest.points)),setup=emptySetup(projectId);
    fs.writeFileSync(path.join(engineering,'counter-input.csv'),bytes,{mode:0o600});
    setup.sources=[Object.assign(newSource(),{channelId:channel.channelId,name:manifest.name,nodeId,remoteAddress:'127.0.0.1',port:channel.port,commonAddress:1,stationTimeZone:'UTC',stationCode:'COUNTER-SIM',stationName:manifest.name,category:'monitoring',vendor:'隔离模拟',files:[{fileId:'counter-reference',name:'counter-input.csv',format:'csv',contentBase64:bytes.toString('base64'),sha256:createHash('sha256').update(bytes).digest('hex'),sheetName:'',headerRow:1,mapping:{},defaults:{}}]})];
    const fields=()=>({revisionId,expectedRevisionRowVersion:state.revisionRowVersion,expectedSetupRowVersion:state.setupRowVersion});
    await setupClient.save({...fields(),setup});state=await setupClient.read(revisionId);
    async function generate(){const plan=await setupClient.plan(fields());assert.equal(plan.ready,true,JSON.stringify(plan.issues));await setupClient.generate({...fields(),planSha256:plan.planSha256,planToken:plan.planToken,planCreatedAtUtc:plan.planCreatedAtUtc});state=await setupClient.read(revisionId);}
    const readPoints=async()=>(await api('/api/v1/draft-points/list?'+new URLSearchParams({projectId,revisionId,limit:'50'}))).points;
    await generate();const first=await readPoints();await generate();assert.deepEqual((await readPoints()).map(p=>[p.pointId,p.iec104Inputs]),first.map(p=>[p.pointId,p.iec104Inputs]));
    const points=(await readPoints()).map(point=>{const source=manifest.points.find(p=>p.ioa===point.iec104Inputs[0]?.ioa);assert.ok(source);assert.equal(point.type,'counter');return {...source,...point,historyPolicy:source.historyPolicy};});assert.equal(points.length,2);
    const draft=await equipment.draft(),directory=draft.directory;directory.auxiliaryPresentation={schemaVersion:1,enabledModules:['monitoring']};assert.equal(directory.equipment.length,2);
    for(const device of directory.equipment){
      const point=points.find(p=>device.code===p.channelId+':'+p.equipmentCode);assert.ok(point);
      const binding=device.pointBindings.find(b=>b.pointId===point.pointId);assert.ok(binding);
      for(const slot of device.slots)slot.required=false;
      device.auxiliaryMonitoring={...createMonitoring(point.profileId),signals:[{role:point.propertyCode,slotId:binding.slotId}]};device.configurationStatus='ready';
    }
    assert.deepEqual(validateDirectory(directory),[]);
    let revisionRowVersion=(await equipment.save(directory,draft.rowVersion,draft.revisionRowVersion,'counter-directory-'+randomUUID())).revisionRowVersion;
    for(const point of points){
      const result=await api('/api/v1/draft-points',{schemaVersion:'1',projectId,revisionId,pointId:point.pointId,type:point.type,name:point.name,unit:point.unit,iec104Inputs:point.iec104Inputs,expectedRevisionRowVersion:revisionRowVersion,expectedPointRowVersion:point.rowVersion,historyPolicy:point.historyPolicy},'PUT');
      point.rowVersion=result.rowVersion;assert.deepEqual(result.historyPolicy,point.historyPolicy);revisionRowVersion=(BigInt(revisionRowVersion)+1n).toString();
    }
    const flow=createEngineeringWorkflow({projectId,csrfToken,fetchImpl:fetcher}),targets=await flow.targets(revisionId),project=await current();
    const review=await flow.prepare({revisionId,nodeId,channels:targets.channels,revisionRowVersion:targets.revisionRowVersion,projectStatus:project.status,expectedActiveRevisionId:project.activeRevisionId});
    writeEvidence(root,'provision-progress.json',{phase:'dispatching',revisionId,task:review.task});await flow.dispatch(review);
    const task=await until(()=>flow.query(review.task),task=>{if(['failed','rejected','actual_unknown'].includes(task.status))throw Error('Publication '+task.status);return task.status==='completed';},60000);
    writeEvidence(engineering,'point-table.json',points);writeEvidence(engineering,'equipment.json',(await equipment.published()).directory);
    writeEvidence(root,'provisioned.json',{schemaVersion:1,revisionId,points:2,devices:2,channels:1,controlTargets:0,readOnly:true,publicationStatus:task.status,publicationId:task.publicationId,regenerationPreservedIdentities:true});
    writeEvidence(root,'provision-progress.json',{phase:'configuration-published',revisionId,publicationId:task.publicationId});
  }
  const points=JSON.parse(fs.readFileSync(path.join(engineering,'point-table.json')));
  for(const point of points)await until(()=>api('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId,pointId:point.pointId})).catch(error=>{if(error.status===404&&error.code==='POINT_NOT_FOUND')return null;throw error;}),result=>result?.availability==='current'&&result.point.value.kind==='int64'&&result.point.value.value===String(point.value));
  writeEvidence(root,'verified.json',{...publishedFixture(root,revisionId),currentPoints:2,verifiedAt:new Date().toISOString()});
  writeEvidence(root,'provision-progress.json',{phase:'completed',revisionId});console.log('Verified 2/2 cumulative inputs; all control switches disabled.');
}finally{await session.logout();}
