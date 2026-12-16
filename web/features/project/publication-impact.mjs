import {createScadaRequester} from '../../shared/http/scada-http.mjs';

const version=value=>typeof value==='string'&&/^[1-9][0-9]{0,19}$/.test(value);
const counter=value=>Number.isSafeInteger(value)&&value>=0&&value<=200000;
const text=(value,max)=>typeof value==='string'&&value.length<=max;

export async function readPublicationImpact(projectId,revisionId,fetcher=globalThis.fetch){
  const request=createScadaRequester(fetcher,{retryBusyReads:true,timeoutMs:30000});
  const body=await request('/api/v1/engineering/publication-impact?'+new URLSearchParams({projectId,revisionId}));
  if(body?.schemaVersion!==1||body.projectId!==projectId||body.revisionId!==revisionId||
    !text(body.activeRevisionId,64)||!version(body.revisionRowVersion)||!version(body.projectRowVersion)||
    !Array.isArray(body.groups)||body.groups.length>24||body.groups.some(group=>
      !['acquisition','forwarding','other'].includes(group?.section)||!text(group.label,80)||
      ![group.added,group.changed,group.removed,group.sensitive].every(counter)||group.sensitive>group.changed||
      !Array.isArray(group.examples)||group.examples.length>6||group.examples.some(item=>
        !text(item?.name,200)||!text(item.before,600)||!text(item.after,600))))
    throw Error('无法核验发布影响，未发布。请重新读取工程。');
  return body;
}

export function needsPublicationImpactReview(report,section){
  return !report.activeRevisionId||report.groups.some(group=>group.section!==section||group.sensitive>0||group.removed>0||
    group.label==='采集通道'&&group.added>0||group.label==='采集来源及导入设置'&&group.added>0);
}

export function samePublicationImpact(before,after){
  return ['projectId','revisionId','activeRevisionId','revisionRowVersion','projectRowVersion']
    .every(key=>before[key]===after[key]);
}

export function confirmPublicationImpact(report,section,document){
  const dialog=document.createElement('dialog');
  dialog.className='eg-dialog publication-impact-dialog';
  dialog.setAttribute('aria-labelledby','publication-impact-heading');
  dialog.style.width='min(680px, 90vw)';
  const append=(tag,value,parent=dialog)=>{
    const node=document.createElement(tag);node.textContent=value;parent.append(node);return node;
  };
  append('h2','确认本次发布范围').id='publication-impact-heading';
  append('p',report.activeRevisionId?'本次生效的是整个工程草稿，不只是当前页面。':'这是工程首次启用，将应用完整工程配置。');
  const list=append('ul','');
  for(const group of report.groups){
    const counts=group.configuration?'配置有变化':[['新增',group.added],['修改',group.changed],['移除',group.removed]].filter(([,count])=>count).map(([label,count])=>label+' '+count).join('、');
    const row=append('li',`${group.label}：${counts}${group.section!==section?'（不在当前页）':''}${group.sensitive&&!group.configuration?`，含 ${group.sensitive} 项连接或输入绑定变更`:''}`,list);
    if(group.examples.length){
      const examples=append('ul','',row);
      for(const item of group.examples)append('li',item.before===item.after?`${item.name}：参数有调整`:`${item.name}：${item.before||'—'} → ${item.after||'—'}`,examples);
      if(group.sensitive>group.examples.length)append('li',`另有 ${group.sensitive-group.examples.length} 项`,examples);
    }
  }
  if(report.groups.some(g=>g.section==='acquisition'&&(g.sensitive||g.removed)))
    append('p','采集地址或点号变化可能影响装置及按地址区间转发。请先核对设备侧点表。');
  const form=append('form','');form.method='dialog';form.className='eg-dialog-footer';
  const cancel=append('button','返回编辑',form);cancel.value='cancel';cancel.className='eg-button';cancel.autofocus=true;
  const confirm=append('button','确认并生效',form);confirm.value='apply';confirm.className='eg-button primary';
  document.body.append(dialog);
  return new Promise(resolve=>{
    dialog.addEventListener('close',()=>{const accepted=dialog.returnValue==='apply';dialog.remove();resolve(accepted);},{once:true});
    dialog.showModal();
  });
}
