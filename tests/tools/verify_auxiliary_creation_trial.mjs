// Read-only verification of the task's private 怀安变 fixture. Never prints auth.
import fs from 'node:fs';
import path from 'node:path';
import {createHash} from 'node:crypto';
const root=path.resolve(process.argv[2]||'runtime/auxiliary-creation-20261017');
const revisionId=process.argv[3]||'draft-189dddbb-1546-440a-aa27-2f0161abad78';
const {origin,projectId}=JSON.parse(fs.readFileSync(path.join(root,'ready.json')));
const access=JSON.parse(fs.readFileSync(path.join(root,'access.json')));
let cookie='',csrfToken='';
async function request(route,body){
 const response=await fetch(origin+route,{method:body?'POST':'GET',headers:{Origin:origin,'Content-Type':'application/json','X-CSRF-Token':csrfToken,...(cookie?{Cookie:cookie}:{})},...(body?{body:JSON.stringify(body)}:{})});
 const session=response.headers.getSetCookie().find(s=>s.startsWith('__Secure-PowerCommSCADA-Session='));if(session)cookie=session.split(';')[0];
 if(!response.ok){const result=await response.json();throw Error(`${response.status} ${result.code}`);}return response;
}
const query=fields=>new URLSearchParams({projectId,...fields});
try{
 const auth=await (await request('/api/v1/auth/login',{schemaVersion:'1',username:access.username,password:access.password})).json();csrfToken=auth.csrfToken;
 const setup=await (await request('/api/v1/engineering/setup?'+query({revisionId}))).json();
 if(!setup.generationInputCurrent||setup.activeRevisionId!==null||setup.channelCount!==0||setup.pointCount!==0)throw Error('Expected an unpublished structural draft without runtime inputs');
 const directory=await (await request('/api/v1/equipment/draft?'+query({revisionId}))).json();
 const screens=await (await request('/api/v1/screens/draft?'+query({revisionId}))).json();
 const plan=await (await request('/api/v1/engineering/plan?'+query({}),{schemaVersion:'1',projectId,revisionId,expectedRevisionRowVersion:setup.revisionRowVersion,expectedSetupRowVersion:setup.setupRowVersion})).json();
 if(!plan.ready||plan.auxiliaryAnalysis.sourceRows!==679||plan.auxiliaryAnalysis.inputSlots!==581||plan.auxiliaryAnalysis.outputRows!==95||plan.auxiliaryAnalysis.reservedRows!==3)throw Error('Source row accounting did not reconcile');
 const originals=[];
 for(const file of [...setup.setup.drawings,...setup.setup.sources.flatMap(s=>s.files)]){
  const response=await request('/api/v1/engineering/file?'+query({revisionId,fileId:file.fileId}));const hash=createHash('sha256');let size=0;
  for await(const bytes of response.body){size+=bytes.length;hash.update(bytes);}
  if(size!==file.size||hash.digest('hex')!==file.sha256)throw Error('Original download digest did not reconcile');
  originals.push({fileId:file.fileId,name:file.name,size,sha256:file.sha256,downloadVerified:true});
 }
 const equipment=directory.directory.equipment;
 const report={origin,projectId,revisionId,projectName:setup.projectName,activeRevisionId:setup.activeRevisionId,revisionRowVersion:setup.revisionRowVersion,setupRowVersion:setup.setupRowVersion,sourceRows:plan.auxiliaryAnalysis.sourceRows,equipment:equipment.length,slots:equipment.reduce((n,e)=>n+e.slots.length,0),bindings:equipment.reduce((n,e)=>n+e.pointBindings.length,0),inputSlots:plan.auxiliaryAnalysis.inputSlots,outputRows:plan.auxiliaryAnalysis.outputRows,reservedRows:plan.auxiliaryAnalysis.reservedRows,placedEquipment:plan.auxiliaryAnalysis.placedEquipment,modules:plan.auxiliaryAnalysis.enabledModules,areas:directory.directory.areas.length,screens:screens.screens,channelCount:setup.channelCount,pointCount:setup.pointCount,originals,publicationIssues:plan.publicationIssues};
 fs.writeFileSync(path.join(root,'verified-project.json'),JSON.stringify(report,null,2));
 const {planToken:unusedPlanToken,...analysisEvidence}=plan;
 fs.writeFileSync(path.join(root,'analysis-report.json'),JSON.stringify(analysisEvidence,null,2));
 console.log(JSON.stringify({verified:true,sourceRows:report.sourceRows,equipment:report.equipment,slots:report.slots,bindings:report.bindings,screens:report.screens.length,placedEquipment:report.placedEquipment,originalDownloads:originals.length,activeRevisionId:report.activeRevisionId}));
}finally{if(cookie)await request('/api/v1/auth/logout',{schemaVersion:'1'});}
