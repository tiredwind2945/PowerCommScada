// User-authorized publication of the retained local simulation review only.
import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import {createEquipmentClient} from '../../web/features/equipment/client.mjs';
import {createScreenClient} from '../../web/features/screens/client.mjs';
import {createSetupClient} from '../../web/src/engineering/setup-client.mjs';
import {createEngineeringWorkflow} from '../../web/src/engineering/workflow.mjs';
import {projectAuxiliarySnapshot} from '../../web/features/auxiliary/projection.mjs';
import {locationMarkers} from '../../web/prototypes/aux-control-review/location-presentation.mjs';
import {overviewRoomMarkers} from '../../web/features/auxiliary/overview-room-markers.mjs';

const root=path.resolve('runtime/auxiliary-creation-20261017'),out=path.join(root,'room-publication-review');
fs.mkdirSync(out,{recursive:true});
const read=name=>JSON.parse(fs.readFileSync(path.join(root,name))),write=(name,data)=>fs.writeFileSync(path.join(out,name),JSON.stringify(data,null,2),{mode:0o600});
const {origin}=read('ready.json'),access=read('access.json'),trial=read('runtime-trial.json');
const projectId='default-project',revisionId=read('outline-review.json').revisionId;
const baseline='draft-15ee61b4-6df6-46c1-a6b0-eb4cae8a417b';
assert.equal(new URL(origin).hostname,'127.0.0.1');
assert.equal(revisionId,'draft-ec66e5d9-2746-4819-9281-c7c785d296d4');
let cookie='',csrfToken='';
async function fetcher(url,options={}){
  const response=await fetch(new URL(url,origin),{...options,headers:{Origin:origin,...options.headers,...(cookie?{Cookie:cookie}:{})},signal:options.signal||AbortSignal.timeout(120000)});
  const raw=response.headers.getSetCookie().find(v=>v.startsWith('__Secure-PowerCommSCADA-Session='));if(raw)cookie=raw.split(';')[0];return response;
}
async function api(url,body){
  const response=await fetcher(url,body?{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify(body)}:{}),result=await response.json();
  if(!response.ok)throw Error(`${response.status}: ${result.code} ${result.message||''}`);return result;
}
csrfToken=(await api('/api/v1/auth/login',{schemaVersion:'1',username:access.username,password:access.password})).csrfToken;
try{
  const current=async()=>(await api('/api/v1/projects?limit=20')).projects.find(p=>p.projectId===projectId);
  let project=await current();assert.ok([baseline,revisionId].includes(project.activeRevisionId),'Active revision changed outside this review');
  const context={projectId,revisionId,csrfToken},ec=createEquipmentClient(context,fetcher),sc=createScreenClient(context,fetcher),setup=createSetupClient({...context,fetchImpl:fetcher});
  const directory=(project.activeRevisionId===revisionId?await ec.published():await ec.draft()).directory;
  const scenes=[];for(const item of (await sc.list(project.activeRevisionId===revisionId)).screens)scenes.push((await sc.get(item.screenId,project.activeRevisionId===revisionId)).scene);
  assert.equal(directory.equipment.length,253);assert.equal(directory.equipment.reduce((n,e)=>n+e.pointBindings.length,0),581);assert.equal(scenes.length,6);
  write('directory.json',directory);write('scenes.json',scenes);
  const models=projectAuxiliarySnapshot({directory,revisionId,preview:true}).devices;
  const report=scenes.map(scene=>{
    const groups=overviewRoomMarkers(scene,locationMarkers(scene,directory.equipment),new Map(models.map(m=>[m.id,m])));
    return {screenId:scene.screenId,name:scene.name,groups:groups.map(g=>({room:g.roomName,type:g.label,count:g.memberCount,members:g.members.map(m=>m.device.name)}))};
  });write('room-report.json',report);
  console.log(JSON.stringify(report.map(s=>({...s,groups:s.groups.filter(g=>g.type==='消防系统')})),null,2));
  if(process.argv.includes('--diagnose')){
    const prior=JSON.parse(fs.readFileSync(path.join(out,'publication.json')));
    const audit=await api('/api/v1/iam/administration?'+new URLSearchParams({schemaVersion:'1',projectId,section:'audit',subjectId:prior.publicationId,limit:'100'}));
    const pointId=read('runtime-simulator.json').devices[0].points[0].id;
    const point=await api('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId:trial.nodeId,pointId}));
    console.log(JSON.stringify({audit:audit.audit,availability:point.availability,configRevision:point.configRevision,receivedTime:point.point?.receivedTime}));
  }
  if(process.argv.includes('--publish')&&project.activeRevisionId!==revisionId){
    const state=await setup.read(revisionId);
    assert.equal(state.setup.auxiliaryDraft.runtime.purpose,'simulation');assert.equal(state.channelCount,1);assert.equal(state.pointCount,581);
    assert.ok(state.setup.sources.every(s=>s.nodeId===trial.nodeId&&s.remoteAddress==='127.0.0.1'&&s.port===trial.simulatorPort),'Only retained local simulation may be published');
    const flow=createEngineeringWorkflow({projectId,csrfToken,fetchImpl:fetcher,requestTimeoutMs:120000}),targets=await flow.targets(revisionId);
    assert.deepEqual(targets.nodes,[trial.nodeId]);
    if(fs.existsSync(path.join(out,'publication.json'))){
      if(!process.argv.includes('--retry-failed'))throw Error('Existing publication requires read-only verification; will not redispatch');
      const prior=await flow.query(JSON.parse(fs.readFileSync(path.join(out,'publication.json'))));
      assert.equal(prior.status,'failed');assert.equal(prior.expectedActualRevision,baseline);
      const value=await api('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId:trial.nodeId,pointId:read('runtime-simulator.json').devices[0].points[0].id}));
      assert.equal(value.availability,'current');assert.equal(value.configRevision,baseline);assert.ok(Date.now()/1000-Number(value.point.receivedTime.seconds)<15);
      assert.ok(!fs.existsSync(path.join(out,'first-failed-publication.json')),'A second automatic retry is not allowed');
      write('first-failed-publication.json',prior);
    }
    const review=await flow.prepare({revisionId,nodeId:trial.nodeId,channels:targets.channels,revisionRowVersion:targets.revisionRowVersion,projectStatus:project.status,expectedActiveRevisionId:baseline});
    write('publication.json',review.task);await flow.dispatch(review);
    let task;for(let i=0;i<240;i++){
      task=await flow.query(review.task);write('publication.json',task);
      if(task.status==='completed')break;
      if(['failed','rejected','actual_unknown','expired'].includes(task.status))throw Error('Publication '+task.status);
      await new Promise(resolve=>setTimeout(resolve,250));
    }
    assert.equal(task.status,'completed','Publication pending; query the saved task');
    project=await current();assert.equal(project.activeRevisionId,revisionId);
    const published=(await ec.published()).directory;assert.deepEqual(published,directory,'Published directory changed');
    for(const scene of scenes)assert.deepEqual((await sc.get(scene.screenId,true)).scene,scene,'Published scene changed');
    write('result.json',{revisionId,revisionNumber:read('outline-review.json').revisionNumber,activeRevisionId:project.activeRevisionId,nodeId:trial.nodeId,status:task.status,equipment:253,points:581,screens:6,verifiedAt:new Date().toISOString()});
    console.log('Published review revision: completed; all directory and scene contents preserved.');
  }
  if(process.argv.includes('--verify')){
    assert.equal((await current()).activeRevisionId,revisionId);
    const ids=read('runtime-simulator.json').devices.flatMap(device=>device.points.map(point=>point.id));assert.equal(ids.length,581);
    for(const pointId of ids){
      let value;for(let attempt=0;attempt<40;attempt++){
        value=await api('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId:trial.nodeId,pointId}));
        if(value.availability==='current'&&value.configRevision===revisionId)break;
        await new Promise(resolve=>setTimeout(resolve,250));
      }
      assert.equal(value.availability,'current');assert.equal(value.configRevision,revisionId);
      assert.ok(Date.now()/1000-Number(value.point.receivedTime.seconds)<30,'Point is stale');
    }
    write('realtime.json',{activeRevisionId:revisionId,nodeId:trial.nodeId,currentPoints:ids.length,verifiedAt:new Date().toISOString()});
    console.log('Verified 581/581 current points at the newly published revision.');
  }
}finally{await api('/api/v1/auth/logout',{schemaVersion:'1'});}
