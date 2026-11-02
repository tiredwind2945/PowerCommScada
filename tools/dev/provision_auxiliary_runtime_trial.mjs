// Explicit synthetic mapping, confined to the retained private loopback trial.
import fs from 'node:fs';
import path from 'node:path';
import {randomUUID} from 'node:crypto';
import {createSetupClient} from '../../web/features/project/setup-client.mjs';
import {createEquipmentClient} from '../../web/features/equipment/client.mjs';
import {createEngineeringWorkflow} from '../../web/features/project/workflow.mjs';
import {runtimeRows,runtimeCsv} from '../../web/features/auxiliary/engineering/auxiliary-runtime.mjs';
const root=path.resolve('runtime/auxiliary-creation-20261017'),read=name=>JSON.parse(fs.readFileSync(path.join(root,name))),write=(name,value)=>fs.writeFileSync(path.join(root,name),JSON.stringify(value,null,2),{mode:0o600});
const {origin}=read('ready.json'),trial=read('runtime-trial.json'),access=read('access.json'),projectId='default-project';
let revisionId=read('verified-project.json').revisionId||'draft-189dddbb-1546-440a-aa27-2f0161abad78';let cookie='',csrfToken='';
async function fetcher(url,options={}){const response=await fetch(new URL(url,origin),{...options,headers:{Origin:origin,...options.headers,...(cookie?{Cookie:cookie}:{})},signal:options.signal||AbortSignal.timeout(240000)});const raw=response.headers.getSetCookie().find(v=>v.startsWith('__Secure-PowerCommSCADA-Session='));if(raw)cookie=raw.split(';')[0];return response;}
async function api(url,body,method='POST'){const response=await fetcher(url,body?{method,headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify(body)}:{});const result=await response.json();if(!response.ok)throw Error(`${url}: ${response.status} ${result.code} ${result.message||''}`);return result;}
const auth=await api('/api/v1/auth/login',{schemaVersion:'1',username:access.username,password:access.password});csrfToken=auth.csrfToken;
const sc=createSetupClient({projectId,csrfToken,fetchImpl:fetcher}),ec=()=>createEquipmentClient({projectId,revisionId,csrfToken},fetcher),flow=createEngineeringWorkflow({projectId,csrfToken,fetchImpl:fetcher,requestTimeoutMs:120000});
const current=async()=>(await api('/api/v1/projects?limit=20')).projects.find(p=>p.projectId===projectId);
const fields=s=>({revisionId,expectedRevisionRowVersion:s.revisionRowVersion,expectedSetupRowVersion:s.setupRowVersion});
if(process.argv.includes('--generate')){
 let state=await sc.read(revisionId);if((await current()).activeRevisionId)throw Error('Already published: retained, refusing to regenerate');
 const directory=(await ec().draft()).directory,beforeIds=directory.equipment.map(e=>({equipmentId:e.equipmentId,slots:e.slots.map(s=>s.slotId),areaId:e.areaId}));
 const candidate=await sc.plan({...fields(state),stage:'runtime'});
 const rows=runtimeRows(candidate.auxiliaryAnalysis.records,directory,state.setup.auxiliaryDraft.runtime?.mappings,p=>p+'-'+randomUUID());
 const slots=new Map(directory.equipment.flatMap(e=>e.slots.map(s=>[s.slotId,s])));
 for(let i=0;i<rows.length;i++){const mapping=rows[i].mapping,slot=slots.get(mapping.slotId);mapping.ioa=10000+i;mapping.typeId=slot.allowedPointTypes.includes('analog')?36:slot.allowedPointTypes.includes('single_point')?30:31;}
 const {generatedTemplateVersion,...input}=state.setup;input.sources=input.sources.map(s=>({...s,nodeId:trial.nodeId,remoteAddress:'127.0.0.1',port:trial.simulatorPort,commonAddress:1,stationTimeZone:'UTC'}));input.auxiliaryDraft.runtime={schemaVersion:1,purpose:'simulation',confirmed:true,mappings:rows.map(r=>r.mapping)};
 console.log(`Saving explicit local simulation mapping (${rows.length} monitored points)…`);await sc.save({...fields(state),setup:input});state=await sc.read(revisionId);
 const plan=await sc.plan(fields(state));const safe={...plan};delete safe.planToken;write('runtime-plan.json',safe);if(!plan.ready)throw Error(JSON.stringify(plan.issues.slice(0,8)));
 await sc.generate({...fields(state),planSha256:plan.planSha256,planToken:plan.planToken,planCreatedAtUtc:plan.planCreatedAtUtc});state=await sc.read(revisionId);
 const after=(await ec().draft()).directory;const afterIds=after.equipment.map(e=>({equipmentId:e.equipmentId,slots:e.slots.map(s=>s.slotId),areaId:e.areaId}));if(JSON.stringify(beforeIds)!==JSON.stringify(afterIds))throw Error('Equipment identities or manual areas changed');
 if(state.channelCount!==1||state.pointCount!==581||after.equipment.reduce((n,e)=>n+e.pointBindings.length,0)!==581)throw Error('Runtime counts differ');
 const simulator={schemaVersion:1,devices:[{id:'huaian-review-source',protocol:'iec104',listenAddress:'127.0.0.1',port:trial.simulatorPort,commonAddress:1,sendIntervalMs:20,points:rows.map((r,i)=>({id:r.mapping.pointId,name:r.name,kind:r.mapping.typeId===36?'real':r.mapping.typeId===30?'singlePoint':'doublePoint',value:r.mapping.typeId===36?20+(i%50):r.mapping.typeId===30?false:1,ioa:r.mapping.ioa,typeId:r.mapping.typeId,intervalMs:3000,...(r.mapping.typeId===36?{waveform:{type:"sine",periodMs:60000,amplitude:.5}}:{})}))}]};
 write('runtime-simulator.json',simulator);fs.writeFileSync(path.join(root,'runtime-mapping.csv'),runtimeCsv(rows),{mode:0o600});
 write('runtime-generated.json',{revisionId,channels:state.channelCount,points:state.pointCount,bindings:581,equipment:after.equipment.length,screens:state.screenCount,purpose:'simulation',activeRevisionId:(await current()).activeRevisionId??null,generatedAt:new Date().toISOString()});console.log('Generated 1 channel, 581 points and 581 bindings; original structure retained; active revision unchanged.');
}
if(process.argv.includes('--publish')){
 const project=await current();if(project.activeRevisionId)throw Error('Existing active revision retained; use --verify');
 const targets=await flow.targets(revisionId),review=await flow.prepare({revisionId,nodeId:trial.nodeId,channels:targets.channels,revisionRowVersion:targets.revisionRowVersion,projectStatus:project.status,expectedActiveRevisionId:project.activeRevisionId??null});
 write('runtime-publication-task.json',review.task);console.log('Publishing to the authenticated local Forward…');await flow.dispatch(review);
 let task;for(let i=0;i<240;i++){task=await flow.query(review.task);if(task.status==='completed')break;if(['failed','rejected','actual_unknown','expired'].includes(task.status))throw Error('Publication '+task.status);await new Promise(r=>setTimeout(r,250));}
 write('runtime-publication-task.json',task);if(task.status!=='completed')throw Error('Publication result pending');console.log('Publication completed.');
}
if(process.argv.includes('--verify')){
 const active=(await current()).activeRevisionId;if(active!==revisionId){if(!fs.existsSync(path.join(root,'runtime-review.json'))||active!==read('runtime-review.json').revisionId)throw Error('Active revision differs');revisionId=active;}
 const state=await sc.read(revisionId),mappings=state.setup.auxiliaryDraft.runtime.mappings;if(state.setup.auxiliaryDraft.runtime.purpose!=='simulation'||mappings.length!==581||state.setup.sources.some(s=>s.nodeId!==trial.nodeId||s.remoteAddress!=='127.0.0.1'||s.port!==trial.simulatorPort))throw Error('Private simulation configuration changed');let count=0;
 for(const m of mappings){let value;for(let i=0;i<30;i++){try{value=await api('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId:trial.nodeId,pointId:m.pointId}));}catch(e){if(!e.message.includes('404'))throw e;}if(value?.availability==='current')break;await new Promise(r=>setTimeout(r,250));}
  if(value?.availability!=='current'||value.configRevision!==revisionId||Date.now()/1000-Number(value.point.receivedTime.seconds)>30)throw Error('Point not current: '+m.pointId);count++;}
 write('runtime-verified.json',{...read('runtime-generated.json'),verifiedAt:new Date().toISOString(),revisionId,nodeId:trial.nodeId,currentPoints:count,publicationStatus:read('runtime-generated.json').revisionId===active?read('runtime-publication-task.json').status:'active_revision_verified',activeRevisionId:active});console.log(`Verified ${count}/${mappings.length} current points from real IEC104 acquisition.`);
}
if(process.argv.includes('--review')){
 const project=await current();if(!project.activeRevisionId)throw Error('Publication must be verified first');
 if(fs.existsSync(path.join(root,'runtime-review.json')))throw Error('Existing review draft retained');
 const draft=await flow.createDraft(project);revisionId=draft.revisionId;const state=await sc.read(revisionId),targets=await flow.targets(revisionId);
 const review=await flow.prepare({revisionId,nodeId:trial.nodeId,channels:targets.channels,revisionRowVersion:targets.revisionRowVersion,projectStatus:project.status,expectedActiveRevisionId:project.activeRevisionId});
 write('runtime-review.json',{revisionId,publicationId:review.task.publicationId,status:review.task.status,nodeId:trial.nodeId,channels:state.channelCount,points:state.pointCount,purpose:'simulation'});console.log('Review draft and pending authorization publication prepared; not dispatched.');
}
await api('/api/v1/auth/logout',{schemaVersion:'1'});
