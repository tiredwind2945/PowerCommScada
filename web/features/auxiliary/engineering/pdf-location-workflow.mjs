import {appendDrawingFolder} from './drawing-folder.mjs';
import {createEngineeringSetupCommands,engineeringSetupFields} from '../../project/engineering-setup-commands.mjs';
import {validateScene} from '../../screens/model.mjs';

export const locationPageKey=page=>`${page.fileId}:${page.page}`;
export function validateLocationReport(plan,{projectId,stationId}){
 const a=plan.locationAnalysis;
 if(plan.generationKind!=='auxiliary_locations'||!a||a.stationId!==stationId||!Array.isArray(a.pages)||!Array.isArray(a.equipment))throw Error('平面图预览范围无法核验，请重新预览。');
 const keys=new Set(),screens=new Set(),devices=new Set();
 for(const p of a.pages){const s=p.preview;
  if(typeof p.fileId!=='string'||!Number.isInteger(p.page)||p.page<1||p.page>64||keys.has(locationPageKey(p))||screens.has(p.screenId)||!s||s.projectId!==projectId||s.screenId!==p.screenId||s.cadBackground?.stationId!==stationId||s.cadBackground?.sourceFileId!==p.fileId||validateScene(s).length)throw Error('平面图轮廓无法核验，请重新预览。');
  keys.add(locationPageKey(p));screens.add(p.screenId);
 }
 const counts={matched:0,preserved:0,pending:0};
 for(const d of a.equipment){
  if(typeof d.equipmentId!=='string'||devices.has(d.equipmentId)||typeof d.name!=='string'||!Number.isInteger(d.pointCount)||d.pointCount<0||!['matched','preserved','ambiguous','unmatched'].includes(d.status))throw Error('设备匹配结果无法核验，请重新预览。');
  devices.add(d.equipmentId);counts[d.status==='matched'?'matched':d.status==='preserved'?'preserved':'pending']++;
  if(d.status==='matched'&&!a.pages.some(p=>p.screenId===d.screenId&&p.preview.elements.some(e=>e.equipmentId===d.equipmentId&&e.placementStatus==='automatic')))throw Error('设备匹配位置无法核验，请重新预览。');
 }
 if(Object.keys(counts).some(k=>a[k]!==counts[k])||plan.ready&&!a.pages.length)throw Error('匹配数量无法核验，请重新预览。');
 return a;
}

// Keep preview and generation separate. All writes use the shared journal,
// signed plan, CAS and readback/recovery commands used by engineering setup.
export function createPdfLocationWorkflow({client,projectId,isCurrent=()=>true,onProgress=()=>{},onSaved=()=>{}}){
 const commands=createEngineeringSetupCommands({client,isCurrent});
 const check=()=>{if(!isCurrent())throw Error('当前工程或会话已切换。');};
 async function inspect(state,fields){
  check();
  const plan=await client.plan({...fields,stage:'locations'});
  check();
  validateLocationReport(plan,{projectId,stationId:fields.stationId});
  return {state,fields,plan};
 }
 return {
  async preview(state,{files,stationId,pages}={}){
   check();let info=state;
   if(files?.length){const setup=await appendDrawingFolder(info,files,client,isCurrent,onProgress);check();onProgress('正在保存图纸原件到草稿…');const saved=await commands.save(info,setup);check();info=saved.state;onSaved(info);}
   const fields={...engineeringSetupFields(info),stationId,...(pages?{locationPages:pages.map(({fileId,page})=>({fileId,page}))}:{})};
   if(pages&&!pages.length)throw Error('请至少选择一张平面图。');
   onProgress('正在提取建筑轮廓并匹配已有设备，请稍候…');
   return inspect(info,fields);
  },
  async generate(preview){
   check();if(!preview?.plan.ready)throw Error('请先完成有效预览。');
   onProgress('正在生成平面图并保存设备位置…');
   const submit=plan=>commands.generate(preview.fields,plan,'locations');
   let saved;
   try{saved=await submit(preview.plan);}
   catch(error){
    // Only this response guarantees rejection before writing and a valid original
    // signature for the current session. Never replay an uncertain operation.
    if(error.status!==409||error.code!=='ENGINEERING_LOCATION_PLAN_EXPIRED'
       ||error.operationId||client.pendingOperation?.())throw error;
    check();
    onProgress('正在重新核对已选图纸和设备位置，无需重新上传…');
    // Keep implicit "all pages" distinct from an explicit subset in the signed plan.
    const refreshed=await inspect(preview.state,preview.fields);
    check();
    if(!refreshed.plan.ready||refreshed.plan.planSha256!==preview.plan.planSha256){
     throw Object.assign(Error('图纸或设备匹配结果有变化，请核对新预览后再生成。'),{updatedPreview:refreshed});
    }
    onProgress('核对结果一致，正在生成平面图并保存设备位置…');
    saved=await submit(refreshed.plan);
   }
   check();onSaved(saved.state);return saved;
  },
  recover:()=>commands.recover(),
 };
}
