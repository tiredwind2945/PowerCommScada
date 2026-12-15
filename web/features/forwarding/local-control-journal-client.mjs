import {createLocalControlRequest,LocalControlHttpError} from './local-control-http.mjs';
export const maxControlJournalBytes=32*1024*1024;
const endpoint='/api/forward-local/v1/control-journal';
const hex=/^[a-f0-9]{64}$/;
const id=/^[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}$/;
const record=value=>!!value&&typeof value==='object'&&!Array.isArray(value);
const keys=(value,names)=>record(value)&&Object.keys(value).length===names.length&&names.every(name=>Object.hasOwn(value,name));
const count=value=>typeof value==='string'&&/^(0|[1-9][0-9]{0,4})$/.test(value)&&Number(value)<=16000;
const schema=value=>value.schemaVersion===1;
const digest=value=>typeof value==='string'&&hex.test(value);
export function checkedControlJournalArchive(value){
  if(!keys(value,['schemaVersion','project','exportedBy','eventsSha256','events'])||!schema(value)
    ||value.project!=='local-project'||typeof value.exportedBy!=='string'||!id.test(value.exportedBy)
    ||!digest(value.eventsSha256)||!Array.isArray(value.events)||value.events.length>16000)
    throw Error('不是可识别的本机控制日志备份。');
  return value;
}
export function checkedControlJournalPreview(value){
  if(!keys(value,['schemaVersion','sha256','commands','unknownInterlocks','active'])||!schema(value)
    ||!digest(value.sha256)||!count(value.commands)||!count(value.unknownInterlocks)
    ||Number(value.unknownInterlocks)>Number(value.commands)||value.active!==false)
    throw Error('日志预览结果无法核验。');
  return value;
}
export function checkedControlJournalRecovery(value){
  if(!keys(value,['schemaVersion','archivedCount','active'])||!schema(value)||!count(value.archivedCount)||value.active!==false)
    throw Error('日志恢复结果无法核验。');
  return value;
}
export function createLocalControlJournalClient({csrfToken,fetchImpl}={}){
  const send=createLocalControlRequest({endpoint,csrfToken,fetchImpl,timeoutMs:30000});
  const request=async(part,body,signal,check,mutation=false)=>{
    let value;
    try{value=await send(part,body,signal,{sensitive:true});}
    catch(error){if(mutation||!error.unknown)throw error;throw new LocalControlHttpError(error.message,{status:error.status});}
    try{return check(value);}catch(error){throw new LocalControlHttpError(error.message,{status:200,unknown:mutation});}
  };
  return {
    backup:signal=>request('/backup',undefined,signal,checkedControlJournalArchive),
    preview:(archive,signal)=>request('/preview',{schemaVersion:1,archive:checkedControlJournalArchive(archive)},signal,checkedControlJournalPreview),
    recover:(archive,expectedSha256,signal)=>{
      if(!digest(expectedSha256))throw Error('必须先核对日志备份的预览摘要。');
      return request('/recover',{schemaVersion:1,archive:checkedControlJournalArchive(archive),expectedSha256,confirmation:'仅恢复历史'},
        signal,checkedControlJournalRecovery,true);
    }
  };
}
export function downloadLocalControlJson(data,name){
  const blob=new Blob([JSON.stringify(data)],{type:'application/json'});
  const url=URL.createObjectURL(blob),a=document.createElement('a');
  a.href=url;a.download=name;document.body.append(a);a.click();a.remove();
  setTimeout(()=>URL.revokeObjectURL(url),1000);
}
