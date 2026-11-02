// Upgrade only the private demo via existing authorized engineering APIs.
import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import {randomUUID,createHash} from 'node:crypto';
import {createEquipmentClient} from '../../../web/features/equipment/client.mjs';
import {createEngineeringWorkflow} from '../../../web/features/project/workflow.mjs';
import {cardDefinitionForCategory} from '../../../web/features/auxiliary/device-cards/definitions.mjs';
import {configureDemoCards} from './card-config.mjs';
const root=path.resolve(process.argv[2]||'runtime/auxiliary-six-module'),read=name=>JSON.parse(fs.readFileSync(path.join(root,name))),write=(name,data)=>{const p=path.join(root,name),t=p+'.tmp';fs.writeFileSync(t,JSON.stringify(data,null,2),{mode:0o600});fs.renameSync(t,p);};
async function main(){
 const manifest=read('manifest.json'),access=read('access.json'),points=read('engineering/point-table.json'),origin=new URL(manifest.origin);
 assert.equal(origin.hostname,'127.0.0.1');assert.equal(manifest.projectId,'default-project');assert.equal(manifest.devices.length,33);assert.equal(points.length,98);
 let cookie='',csrfToken='';
 async function fetcher(url,options={}){const response=await fetch(new URL(url,origin),{...options,headers:{Origin:origin.origin,...options.headers,...(cookie?{Cookie:cookie}:{})},signal:options.signal||AbortSignal.timeout(30000)});const c=response.headers.getSetCookie().find(v=>v.startsWith('__Secure-PowerCommSCADA-Session='));if(c)cookie=c.split(';')[0];return response;}
 async function api(url,body){const response=await fetcher(url,body?{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify(body)}:{});const result=await response.json();if(!response.ok)throw new Error(`${response.status}: ${result.message||result.code}`);return result;}
 csrfToken=(await api('/api/v1/auth/login',{schemaVersion:'1',username:access.username,password:access.password})).csrfToken;
 try{
  const projectId=manifest.projectId,client=createEquipmentClient({projectId,csrfToken},fetcher),published=await client.published();
  if(published.directory.equipment.every(e=>cardDefinitionForCategory(e.category))){console.log('已发布工程已有全部专属类型，未重复修改。');return;}
  if(fs.existsSync(path.join(root,'card-upgrade.json')))throw new Error('已有卡片升级记录；请核验原任务，脚本不会重复提交或下发。');
  const project=(await api('/api/v1/projects?limit=20')).projects.find(p=>p.projectId===projectId);
  assert.equal(project.activeRevisionId,published.revisionId);
  const pointIds=points.map(p=>p.pointId).sort(),equipmentIds=published.directory.equipment.map(e=>e.equipmentId).sort();
  const evidence={schemaVersion:1,status:'creating_draft',baseRevisionId:project.activeRevisionId,revisionId:'auxiliary-cards-v1',equipment:33,points:98,pointIdsSha256:createHash('sha256').update(JSON.stringify(pointIds)).digest('hex')};
  write('card-upgrade.json',evidence);
  const flow=createEngineeringWorkflow({projectId,csrfToken,fetchImpl:fetcher,makeId:p=>p==='draft'?evidence.revisionId:p+'-'+randomUUID()});
  const draft=await flow.createDraft(project);evidence.status='saving_directory';write('card-upgrade.json',evidence);
  const editor=createEquipmentClient({projectId,revisionId:draft.revisionId,csrfToken},fetcher),body=await editor.draft();
  const configured=configureDemoCards(manifest,structuredClone(body.directory),points);
  assert.deepEqual(configured.equipment.map(e=>e.equipmentId).sort(),equipmentIds);
  assert.deepEqual(configured.equipment.map(e=>[e.equipmentId,e.pointBindings]).sort(),body.directory.equipment.map(e=>[e.equipmentId,e.pointBindings]).sort());
  evidence.operationId='cards-'+randomUUID();write('card-upgrade.json',evidence);
  await editor.save(configured,body.rowVersion,body.revisionRowVersion,evidence.operationId);
  const targets=await flow.targets(draft.revisionId);assert.equal(targets.channels.length,6);
  const review=await flow.prepare({revisionId:draft.revisionId,nodeId:manifest.nodeId,channels:targets.channels,revisionRowVersion:targets.revisionRowVersion,projectStatus:project.status,expectedActiveRevisionId:project.activeRevisionId});
  evidence.publicationId=review.task.publicationId;evidence.status='dispatching';write('card-upgrade.json',evidence);
  await flow.dispatch(review);
  let task;for(let n=0;n<240;n++){task=await flow.query(review.task);if(task.status==='completed')break;if(['failed','rejected','actual_unknown','expired'].includes(task.status))throw new Error('卡片工程发布状态：'+task.status);await new Promise(r=>setTimeout(r,250));}
  if(task?.status!=='completed')throw new Error('发布尚未完成；请核验原任务。');
  const after=await client.published();assert.equal(after.revisionId,draft.revisionId);assert.deepEqual(after.directory.equipment.map(e=>e.equipmentId).sort(),equipmentIds);
  assert.deepEqual([...new Set(after.directory.equipment.flatMap(e=>e.pointBindings.map(b=>b.pointId)))].sort(),pointIds);
  evidence.status='completed';evidence.completedAt=new Date().toISOString();evidence.types=[...new Set(after.directory.equipment.map(e=>cardDefinitionForCategory(e.category)?.id))].sort();write('card-upgrade.json',evidence);
  write('engineering/equipment.json',after.directory);
  const provisioned={...read('provisioned.json'),revisionId:draft.revisionId,publicationId:evidence.publicationId,cardTypes:evidence.types};write('provisioned.json',provisioned);
  write('verified.json',{...read('verified.json'),...provisioned});
  if(fs.existsSync(path.join(root,'ready.json')))write('ready.json',{...read('ready.json'),...provisioned});
  console.log(JSON.stringify(evidence,null,2));
 }finally{await api('/api/v1/auth/logout',{schemaVersion:'1'});}
}
main().catch(error=>{console.error(error.message);process.exitCode=1;});
