// Authorized local review only. Retains the published simulation and its identities.
import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import {createSetupClient} from '../../web/features/project/setup-client.mjs';
import {createEquipmentClient} from '../../web/features/equipment/client.mjs';
import {createScreenClient} from '../../web/features/screens/client.mjs';
import {createEngineeringWorkflow} from '../../web/features/project/workflow.mjs';

const root=path.resolve('runtime/auxiliary-creation-20261017');
const compactReview=process.argv.includes('--compact');
const read=name=>JSON.parse(fs.readFileSync(path.join(root,name)));
const write=(name,value)=>fs.writeFileSync(path.join(root,name),JSON.stringify(value,null,2),{mode:0o600});
const {origin}=read('ready.json'),access=read('access.json'),projectId='default-project';
const expectedActive='draft-15ee61b4-6df6-46c1-a6b0-eb4cae8a417b';
if(new URL(origin).hostname!=='127.0.0.1')throw Error('Private loopback trial required');
let cookie='',csrfToken='';
async function fetcher(url,options={}){
  const response=await fetch(new URL(url,origin),{...options,headers:{Origin:origin,...options.headers,...(cookie?{Cookie:cookie}:{})},signal:options.signal||AbortSignal.timeout(240000)});
  const session=response.headers.getSetCookie().find(v=>v.startsWith('__Secure-PowerCommSCADA-Session='));if(session)cookie=session.split(';')[0];return response;
}
async function api(url,body){
  const response=await fetcher(url,body?{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify(body)}:{}),result=await response.json();
  if(!response.ok)throw Error(`${response.status}: ${result.code} ${result.message||''}`);return result;
}
const auth=await api('/api/v1/auth/login',{schemaVersion:'1',username:access.username,password:access.password});csrfToken=auth.csrfToken;
try{
  const project=(await api('/api/v1/projects?limit=20')).projects.find(p=>p.projectId===projectId);
  assert.equal(project.activeRevisionId,expectedActive,'Published revision changed; review paused');
  const flow=createEngineeringWorkflow({projectId,csrfToken,fetchImpl:fetcher,requestTimeoutMs:120000});
  let review;
  if(fs.existsSync(path.join(root,'outline-review.json')))review=read('outline-review.json');
  else{const draft=await flow.createDraft(project);review={revisionId:draft.revisionId,revisionNumber:draft.revisionNumber,basedOnRevisionId:draft.basedOnRevisionId};write('outline-review.json',review);}
  const {revisionId}=review,context={projectId,revisionId,csrfToken};
  const setup=createSetupClient({...context,fetchImpl:fetcher}),equipment=createEquipmentClient(context,fetcher),screens=createScreenClient(context,fetcher);
  const before=await setup.read(revisionId),directoryBefore=(await equipment.draft()).directory;
  const beforeScenes=compactReview?await Promise.all((await screens.list()).screens.map(async item=>(await screens.get(item.screenId)).scene)):[];
  if(compactReview&&!process.argv.includes('--verify'))write('compact-plan-review/before-scenes.json',beforeScenes);
  const identities=d=>d.equipment.map(e=>({equipmentId:e.equipmentId,slots:e.slots,pointBindings:e.pointBindings}));
  if(!process.argv.includes('--verify')){
    const fields={revisionId,expectedRevisionRowVersion:before.revisionRowVersion,expectedSetupRowVersion:before.setupRowVersion,stage:'layout'};
    console.log('Checking source PDF and generating a layout-only review draft…');
    const plan=await setup.plan(fields);const {planToken,...safe}=plan;write('outline-plan.json',safe);
    if(!plan.ready)throw Error(JSON.stringify(plan.issues));
    await setup.generate({...fields,planSha256:plan.planSha256,planToken,planCreatedAtUtc:plan.planCreatedAtUtc});
  }
  const after=await setup.read(revisionId),directory=(await equipment.draft()).directory;
  assert.deepEqual(identities(directory),identities(directoryBefore),'Stable equipment/slot/binding identities must survive');
  assert.equal(after.channelCount,1);assert.equal(after.pointCount,581);assert.equal(directory.equipment.length,253);
  assert.equal(directory.equipment.reduce((n,e)=>n+e.pointBindings.length,0),581);
  const list=await screens.list(),scenes=[];
  for(const item of list.screens)scenes.push((await screens.get(item.screenId)).scene);
  assert.equal(scenes.length,6,'All six selected floor plans must remain');
  const placed=new Map();
  for(const scene of scenes){
    assert.ok(scene.cadBackground?.plan.layers.some(l=>l.name==='pdf:wall'));
    assert.ok(scene.cadBackground.plan.layers.some(l=>l.name==='pdf:schematic-v2'),'Room-level schematic required');
    assert.equal(scene.width,960);assert.equal(scene.height,560);
    if(compactReview)assert.ok(scene.cadBackground.plan.layers.some(l=>l.name==='pdf:compact-v1'),'Compact room outlines required');
    assert.ok(!scene.elements.some(e=>!e.equipmentId),'No staging rack outside the building diagram');
    assert.ok(!scene.elements.some(e=>e.kind==='image'),'Default plan must use native vectors');
    assert.ok(scene.resources.some(r=>r.mediaType==='image/jpeg'),'Source comparison retained');
    for(const e of scene.elements.filter(e=>e.equipmentId)){
      assert.ok(['provisional','automatic','manual'].includes(e.placementStatus));
      assert.ok(e.x>=0&&e.y>=0&&e.x+e.width<=960&&e.y+e.height<=560,'Device must remain inside the diagram');
      if(placed.has(e.equipmentId))assert.equal(placed.get(e.equipmentId),scene.screenId,'Equipment may appear only on one floor');
      placed.set(e.equipmentId,scene.screenId);
    }
  }
  assert.equal(placed.size,253);
  if(compactReview)for(const old of beforeScenes){const current=scenes.find(s=>s.screenId===old.screenId);assert.deepEqual(current.elements,old.elements,'A compact-wall upgrade must retain every equipment element and coordinate');assert.deepEqual(current.resources,old.resources,'Source comparison images must be retained');}

  const baselineFile=path.join(root,'schematic-before-scenes.json');
  if(fs.existsSync(baselineFile))for(const old of JSON.parse(fs.readFileSync(baselineFile))){
    const next=scenes.find(s=>s.screenId===old.screenId),bounds=old.cadBackground.plan.bounds,t=old.cadBackground.transform;
    for(const e of old.elements.filter(e=>e.placementStatus==='manual'&&e.kind!=='text')){
      const actual=next.elements.find(n=>n.id===e.id);assert.equal(actual.placementStatus,'manual');
      const x=70+((e.x+e.width/2-t.offsetX)/t.scale-bounds[0])/(bounds[2]-bounds[0])*820;
      const y=488-((t.offsetY-e.y-e.height/2)/t.scale-bounds[1])/(bounds[3]-bounds[1])*424;
      assert.ok(Math.abs(actual.x+actual.width/2-x)<.001&&Math.abs(actual.y+actual.height/2-y)<.001,'Manual relative position retained');
    }
  }
  assert.equal((await api('/api/v1/projects?limit=20')).projects.find(p=>p.projectId===projectId).activeRevisionId,expectedActive);
  const result={...review,verifiedAt:new Date().toISOString(),activeRevisionId:expectedActive,channels:1,points:581,equipment:253,placed:placed.size,
    floors:scenes.map(s=>({screenId:s.screenId,name:s.name,segments:s.cadBackground.plan.segments.length,equipment:new Set(s.elements.filter(e=>e.equipmentId).map(e=>e.equipmentId)).size,provisional:new Set(s.elements.filter(e=>e.placementStatus==='provisional').map(e=>e.equipmentId)).size}))};
  write('outline-review.json',result);write('outline-review-scenes.json',scenes);
  if(compactReview){write('compact-plan-review/result.json',result);write('compact-plan-review/after-scenes.json',scenes);}
  console.log(JSON.stringify(result));
}finally{await api('/api/v1/auth/logout',{schemaVersion:'1'});}
