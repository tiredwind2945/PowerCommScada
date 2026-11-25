// Review-only menu and bounded page-memory journal. No policy execution or persistence.
export function renderControlMenu({label,scope,deviceId='',section='equipment',type='',esc,icon}){
 const target=`data-runtime-device="${esc(deviceId)}"`;
 return `<details class="v2-card-menu"><summary aria-label="${esc(label)}更多">更多 ${icon('list')}</summary><div class="v2-card-menu-items" role="group" aria-label="${esc(label)}相关操作">
  <button type="button" data-runtime-policy="${esc(scope)}" ${target}>${icon('clock')}查看生效策略</button>
  <button type="button" data-operation-history="${esc(scope)}" ${target}>${icon('list')}本页操作记录</button>
  ${scope==='security'?`<button type="button" data-review-route="accessGrants">${icon('door')}通行管理</button>`:''}
  <button type="button" data-review-route="${esc(section)}" data-review-device="${esc(deviceId)}" data-review-type="${esc(type)}">${icon('building')}编辑配置</button>
 </div></details>`;
}

export function createLocalOperationJournal(capacity=60){
 let sequence=0;
 const records=[];
 return {
  canAppend(){return records.length<capacity||records.some(record=>!record.entries.some(entry=>['unanswered','failed'].includes(entry.outcome)));},
  append({siteId,action,entries,detail='',time,incidentId=''}){
   const record={id:++sequence,siteId,incidentId,action,detail,time,entries:entries.map(entry=>({...entry}))};
   if(records.length>=capacity){const index=records.findLastIndex(record=>!record.entries.some(entry=>['unanswered','failed'].includes(entry.outcome)));if(index<0)throw new Error('待核查记录已满');records.splice(index,1);}
   records.unshift(record);
   return record;
  },
  list({siteId,scope='all',deviceId=''}={}){
   return records.filter(record=>record.siteId===siteId).map(record=>({...record,entries:record.entries.filter(entry=>(!deviceId||entry.id===deviceId)&&(scope==='all'||(scope==='security'?['door','infrared'].includes(entry.type):entry.type===scope)))})).filter(record=>record.entries.length);
  },
  clear(){records.length=0;}
 };
}
