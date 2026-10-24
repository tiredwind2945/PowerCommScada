import {createEquipmentClient} from './client.mjs';
import {newStableId} from './model.mjs';
import {prepareProjectTemplateApplications} from './project-template-applications.mjs';
import {projectTemplateVersion,templateCanonical} from './project-templates.mjs';
import {persistPendingEquipmentOperation,clearPendingEquipmentOperation,readPendingEquipmentOperation} from './pending.mjs';
const seals=new WeakMap(),canonical=templateCanonical;
const scope=context=>JSON.stringify([context.actorUserId,context.projectId,context.revisionId,context.epoch,context.refreshVersion]);
const observe=(fn,value)=>{try{fn?.(structuredClone(value));}catch{/* A view cannot change a durable result. */}};
export async function prepareProjectTemplateBatch(plan,directory,context,page,{signal,points,alarms,includeSuggestions=true,now=performance.now()}={}){
 if(!context.editable||context.visible===false||!page||canonical(page.directory)!==canonical(directory)||!plan?.changes?.length||plan.changes.length>10)throw Error('逐设备提交需先保存目录，再选择最多10台不同设备。');
 const items=[],shared=new Map();
 for(const change of plan.changes){
  const prepared=includeSuggestions?await prepareProjectTemplateApplications({changes:[change]},directory,context,page.revisionRowVersion,{signal,...(points?{points}:{}),...(alarms?{alarms}:{})}):{applications:[],summary:[]};
  const applications=[];
  for(const application of prepared.applications){
   // Every device uses the same frozen template version. A shared point's
   // identical advice is installed once, then preserved by subsequent items.
   const slot=change.after.projectTemplate.slots.find(mapping=>mapping.slotId===application.slotId);
   const key=application.mode+'/'+change.after.pointBindings.find(binding=>binding.slotId===application.slotId).pointId;
   const advice=projectTemplateVersion(directory,change.after.projectTemplate)?.definition.suggestions.find(suggestion=>suggestion.slotId===slot.definitionId)?.[application.mode];
   if(!advice)throw Error('固定版本的策略建议闭包不完整，请重新读取模板。');
   const signature=templateCanonical(advice),previous=shared.get(key);
   if(previous){
    if(previous!==signature)throw Error('同批共享点的模板策略建议冲突，请先逐条确定策略，再重新预览采用。');
    prepared.summary.push({mode:application.mode,status:'preserved',message:'同批共享点建议由前项提交；本项保留原策略'});continue;
   }
   shared.set(key,signature);applications.push(application);
  }
  items.push({equipmentId:change.equipmentId,name:change.name,operationId:newStableId('operation'),applications,summary:prepared.summary});
 }
 const review={schemaVersion:1,revisionRowVersion:page.revisionRowVersion,directoryRowVersion:page.rowVersion,items};
 seals.set(review,{scope:scope(context),created:now,content:canonical(review),directory:structuredClone(directory),changes:structuredClone(plan.changes),started:false});
 return review;
}
function sealFor(review,context,now,stillCurrent){
 const seal=seals.get(review),elapsed=now-(seal?.created??NaN);
 if(!seal||seal.scope!==scope(context)||seal.content!==canonical(review)||!context.editable||context.visible===false||stillCurrent?.()===false||!Number.isFinite(elapsed)||elapsed<0||elapsed>=120000)throw Error('逐设备固定预览已失效，请重新读取目录并预览。');
 return seal;
}
export async function executeProjectTemplateBatch(review,context,{signal,client=createEquipmentClient(context),storage,onProgress,onPending,stillCurrent,now=()=>performance.now()}={}){
 const seal=sealFor(review,context,now(),stillCurrent);if(seal.started)throw Error('本批次已经启动，请核对原操作，不能再次提交。');seal.started=true;
 const report={schemaVersion:1,pending:null,items:review.items.map(item=>({equipmentId:item.equipmentId,name:item.name,operationId:item.operationId,status:'notSubmitted',message:'尚未提交'}))};
 let expected=structuredClone(seal.directory),revision=review.revisionRowVersion,directoryVersion=review.directoryRowVersion;
 observe(onProgress,report);
 for(let index=0;index<review.items.length;++index){
  const item=review.items[index];let pendingSaved=false,writeStarted=false;
  try{
   sealFor(review,context,now(),stillCurrent);signal?.throwIfAborted();
   const current=await client.draft(signal);
   if(current.rowVersion!==directoryVersion||current.revisionRowVersion!==revision||canonical(current.directory)!==canonical(expected))throw Error('目录或草稿已被其他操作修改，后续设备尚未提交。');
   const candidate=structuredClone(expected),change=seal.changes[index];
   candidate.equipment=candidate.equipment.map(device=>device.equipmentId===item.equipmentId?structuredClone(change.after):device);
   sealFor(review,context,now(),stillCurrent);signal?.throwIfAborted();
   if(!persistPendingEquipmentOperation(context,item.operationId,storage))throw Error('无法保留原操作凭证，未提交本设备。');
   pendingSaved=true;report.pending=readPendingEquipmentOperation(context,storage);observe(onPending,report.pending);
   writeStarted=true;
   const receipt=await client.save(candidate,directoryVersion,revision,item.operationId,signal,item.applications);
   // Server receipts have already passed the normal client's exact scope and
   // operation-ID validation. Never rerun a successful item after refresh.
   clearPendingEquipmentOperation(context,item.operationId,storage);pendingSaved=false;report.pending=null;observe(onPending,null);
   expected=candidate;revision=receipt.revisionRowVersion;directoryVersion=receipt.directoryRowVersion;
   report.items[index].status='confirmed';report.items[index].message='设备目录与选定策略已共同提交';report.items[index].receipt=receipt;observe(onProgress,report);
  }catch(error){
   const uncertain=writeStarted&&(!error.status||error.status===502||error.status>=500);
   if(pendingSaved&&!uncertain){clearPendingEquipmentOperation(context,item.operationId,storage);report.pending=null;observe(onPending,null);}
   report.items[index].status=uncertain?'unknown':'rejected';report.items[index].message=error.message;report.error={message:error.message,status:error.status||0};
   observe(onProgress,report);break;
  }
 }
 return report;
}
