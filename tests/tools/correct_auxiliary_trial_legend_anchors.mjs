// Correct only the inspected material-table false positives in this private trial.
// All writes use the existing authorized SCADA APIs and current CAS versions.
import fs from 'node:fs';
import path from 'node:path';
import {randomUUID} from 'node:crypto';
const root=path.resolve(process.argv[2]||'runtime/auxiliary-creation-20261017');
const {origin,projectId}=JSON.parse(fs.readFileSync(path.join(root,'ready.json')));
const access=JSON.parse(fs.readFileSync(path.join(root,'access.json')));
const evidence=JSON.parse(fs.readFileSync(path.join(root,'analysis-report.json')));
const revisionId=evidence.revisionId;
const rejected=evidence.auxiliaryAnalysis.equipmentLocations.filter(v=>v.page===2&&['紧急报警按钮','水位传感器'].includes(v.text));
const ids=new Set(rejected.map(v=>v.equipmentId));
let cookie='',csrfToken='';
async function api(route,body,method=body?'POST':'GET'){
 const response=await fetch(origin+route,{method,headers:{Origin:origin,'Content-Type':'application/json','X-CSRF-Token':csrfToken,...(cookie?{Cookie:cookie}:{})},...(body?{body:JSON.stringify(body)}:{})});
 const session=response.headers.getSetCookie().find(s=>s.startsWith('__Secure-PowerCommSCADA-Session='));if(session)cookie=session.split(';')[0];
 const value=await response.json();if(!response.ok)throw Error(`${response.status} ${value.code}`);return value;
}
const query=fields=>new URLSearchParams({projectId,revisionId,...fields});
try{
 const auth=await api('/api/v1/auth/login',{schemaVersion:'1',username:access.username,password:access.password});csrfToken=auth.csrfToken;
 const list=await api('/api/v1/screens/draft?'+query({}));let removedElements=0,titleCorrections=0;
 for(const item of list.screens){
  const record=await api('/api/v1/screens/draft?'+query({screenId:item.screenId}));
  const scene=record.scene,kept=scene.elements.filter(e=>!ids.has(e.equipmentId));let changed=kept.length!==scene.elements.length;
  removedElements+=scene.elements.length-kept.length;scene.elements=kept;
  if(/^(详见|参见|见图)/.test(scene.name)){
   const page=scene.elements.map(e=>e.text?.match(/^PDF第(\d+)页/)).find(Boolean)?.[1];
   if(page){scene.name=`PDF第${page}页`;titleCorrections++;changed=true;}
  }
  if(changed)await api('/api/v1/screens/draft',{schemaVersion:1,projectId,revisionId,expectedScreenRowVersion:record.rowVersion,expectedRevisionRowVersion:record.revisionRowVersion,scene},'PUT');
 }
 const current=await api('/api/v1/equipment/draft?'+query({}));let clearedEquipment=0;
 for(const equipment of current.directory.equipment)if(ids.has(equipment.equipmentId)&&equipment.areaId){
  equipment.areaId='';equipment.description=equipment.description.replace(' PDF唯一同名文字锚点自动定位，尚待现场复核。','');clearedEquipment++;
 }
 if(clearedEquipment)await api('/api/v1/equipment/draft',{schemaVersion:1,projectId,revisionId,expectedRevisionRowVersion:current.revisionRowVersion,expectedDirectoryRowVersion:current.rowVersion,operationId:'legend-correction-'+randomUUID(),directory:current.directory},'PUT');
 const report={projectId,revisionId,removedElements,titleCorrections,clearedEquipment,activeRevisionChanged:false};
 fs.writeFileSync(path.join(root,'legend-correction.json'),JSON.stringify(report,null,2));console.log(JSON.stringify(report));
}finally{if(cookie)await api('/api/v1/auth/logout',{schemaVersion:'1'});}
