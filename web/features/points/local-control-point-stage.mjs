import {createLocalControlRequest} from '../forwarding/local-control-http.mjs';

export const localControlTargetsEndpoint='/api/forward-local/v1/control-targets';
const hex=/^[a-f0-9]{64}$/;
const id=/^[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}$/;
const positive=/^[1-9][0-9]{0,19}$/;
export const labels={open:'分闸',close:'合闸',setpoint:'遥调'};
const validTarget=t=>id.test(t?.targetId||'')&&id.test(t.channelId||'')&&id.test(t.pointId||'')&&id.test(t.equipmentId||'')
  &&Object.hasOwn(labels,t.action)&&Number.isInteger(t.ca)&&t.ca>=1&&t.ca<=65535&&Number.isInteger(t.ioa)&&t.ioa>=0&&t.ioa<=16777215
  &&typeof t.editable==='boolean'
  &&(t.action!=='setpoint'||['unit','minimum','maximum','step','feedbackPointId','tolerance'].every(key=>typeof t[key]==='string'));
export function checkedLocalControlCatalog(data){
  if(data?.schemaVersion!==1||typeof data.available!=='boolean'||typeof data.stale!=='boolean'||typeof data.editable!=='boolean'
      ||typeof data.catalogSha256!=='string'||data.catalogSha256!==''&&!hex.test(data.catalogSha256)
      ||data.available&&(!positive.test(data.acquisitionGeneration)||!hex.test(data.acquisitionSha256))
      ||!Array.isArray(data.targets)||data.targets.length>256||!data.targets.every(validTarget)
      ||new Set(data.targets.map(t=>t.targetId)).size!==data.targets.length)
    throw Error('控制点目录响应无法核验，请重新读取。');
  return data;
}
export function listStagedTargets(catalog,operations=[]){
  const rows=[...(catalog?.targets||[])];
  for(const operation of operations){
    const index=rows.findIndex(row=>row.targetId===operation.key);
    if(operation.action==='remove'){
      if(index>=0)rows.splice(index,1);
    }else if(index>=0)rows[index]=operation.view;
    else if(operation.target.afterTargetId){
      const after=rows.findIndex(row=>row.targetId===operation.target.afterTargetId);
      if(after>=0)rows.splice(after+1,0,operation.view);
    }else rows.push(operation.view);
  }
  return rows;
}
export async function applyLocalControlPointStage(csrfToken,stage){
  const {catalog,operations}=stage;
  if(!catalog?.editable||!operations.length)throw Error('没有可保存的遥控遥调点修改。');
  const request=createLocalControlRequest({endpoint:localControlTargetsEndpoint,csrfToken});
  const body=await request('/apply',{schemaVersion:1,acquisitionSha256:catalog.acquisitionSha256,
    expectedCatalogSha256:catalog.catalogSha256,
    operations:operations.map(({action,target,targetId})=>action==='remove'?{action,targetId}:{action,target})});
  try{
    const current=checkedLocalControlCatalog(body);
    if(!current.available||current.acquisitionGeneration!==catalog.acquisitionGeneration||
      current.acquisitionSha256!==catalog.acquisitionSha256||current.catalogSha256===catalog.catalogSha256)
      throw Error();
    return current;
  }catch{throw Object.assign(Error('保存结果待核验，请重新读取控制点，不要重复保存。'),{unknown:true});}
}
