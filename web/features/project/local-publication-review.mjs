import {createLocalControlRequest} from '../forwarding/local-control-http.mjs';
import {localControlTargetsEndpoint} from '../points/local-control-point-stage.mjs';

const sections=[['channels','采集通道'],['points','采集点位'],['destinations','转发目标'],['mappings','转发映射']];
const canonical=value=>Array.isArray(value)?value.map(canonical):value&&typeof value==='object'
  ?Object.fromEntries(Object.keys(value).sort().map(key=>[key,canonical(value[key])])):value;
export function localPublicationImpact(before,after){
  return sections.map(([key,label])=>{
    const old=new Map(before[key].map(row=>[row.id,row]));
    let added=0,changed=0,removed=0,readdressed=0;
    for(const row of after[key]){
      const previous=old.get(row.id);old.delete(row.id);
      if(!previous)added++;
      else if(JSON.stringify(canonical(previous))!==JSON.stringify(canonical(row))){
        changed++;
        if((key==='points'||key==='mappings')&&previous.address!==row.address)readdressed++;
      }
    }
    removed=old.size;
    return {label,added,changed,removed,readdressed};
  }).filter(row=>row.added||row.changed||row.removed);
}
export function localControlPublicationImpact(before,after,references=[]){
  const index=(configuration,key)=>new Map(configuration[key].map(row=>[row.id,row]));
  const oldPoints=index(before,'points'),newPoints=index(after,'points'),oldChannels=index(before,'channels'),newChannels=index(after,'channels');
  const changed=(old,current,key,fields)=>fields.some(field=>old.get(key)?.[field]!==current.get(key)?.[field]);
  return references.flatMap(row=>{
    const affected=changed(oldChannels,newChannels,row.channelId,['protocol','host','port','commonAddress','enabled','localAddress'])
      ||[row.pointId,row.feedbackPointId].filter(Boolean).some(id=>changed(oldPoints,newPoints,id,['channelId','type','typeId','address','unit','enabled']));
    return affected?[{name:oldPoints.get(row.pointId)?.name||row.pointId,ioa:row.ioa,action:row.action}]:[];
  });
}
export async function reviewLocalPublication(before,after,document=globalThis.document){
  const impact=localPublicationImpact(before,after);
  if(!impact.length)return;
  let catalog=null;
  try{
    const request=createLocalControlRequest({endpoint:localControlTargetsEndpoint,timeoutMs:4000});
    const reply=await request();
    if(reply?.schemaVersion===1&&Array.isArray(reply.reviewReferences)&&reply.reviewReferences.length<=256)
      catalog=reply;
  }catch{/* A review permission or connection error is not proof of no dependencies. */}
  const dialog=document.createElement('dialog');
  dialog.className='eg-dialog publication-impact-dialog';
  dialog.setAttribute('aria-labelledby','local-publication-title');
  const add=(tag,value,parent=dialog)=>{const node=document.createElement(tag);node.textContent=value;parent.append(node);return node;};
  add('h2','确认生效范围').id='local-publication-title';
  add('p','只有确认后才会应用以下变更，现有通道可能重连。');
  const list=add('ul','');
  for(const row of impact)add('li',`${row.label}：新增 ${row.added}，修改 ${row.changed}，删除 ${row.removed}${row.readdressed?`（其中改地址 ${row.readdressed}）`:''}`,list);
  if(catalog?.reviewReferences.length){
    const references=catalog.reviewReferences;
    const affected=localControlPublicationImpact(before,after,references);
    add('p',`本次会生成新的运行配置版本。已有 ${references.length} 条遥控遥调点的绑定需要复核，不能沿用旧版本。`);
    if(affected.length){
      add('p',`其中 ${affected.length} 条的关联点或通道参数有变化：`);
      const examples=add('ul','');
      for(const row of affected.slice(0,8))add('li',`${row.name} · 设备命令点号 ${row.ioa}`,examples);
      if(affected.length>8)add('li',`另有 ${affected.length-8} 条。`,examples);
    }
  }else if(!catalog||catalog.stale){
    add('p','无法完整核对遥控遥调依赖。若已配置控制点，请先核对关联点和运行版本，再决定是否生效。');
  }
  const form=add('form','');form.method='dialog';form.className='eg-dialog-footer';
  const stay=add('button','返回编辑',form);stay.value='stay';stay.className='eg-button';stay.autofocus=true;
  const apply=add('button','确认并生效',form);apply.value='apply';apply.className='eg-button primary';
  document.body.append(dialog);
  if(!await new Promise(resolve=>{
    dialog.addEventListener('close',()=>{dialog.remove();resolve(dialog.returnValue==='apply');},{once:true});
    dialog.showModal();
  }))throw new DOMException('本次未生效，修改仍保留。','AbortError');
}
