// Standalone loopback mock fixture; never calls the running service.
import React from 'react';
import {createRoot} from 'react-dom/client';
import {LocalControlRoutePanel} from '../features/forwarding/LocalControlRoutePanel.jsx';
import '../workspaces/engineering/engineering.css';
import '../shared/ui/controls.css';

const target={targetId:'action-1',equipmentId:'simulated-device',pointId:'out',action:'close',revision:'r1',sourceGeneration:'6',unit:''};
const state={schemaVersion:1,available:true,active:false,generation:'0',draftSha256:'',published:[],draft:null,targets:[target],
  project:'local-project',targetRevision:'r1',permissions:{edit:true,publish:true,export:true,import:true,rollback:true,journalExport:true,journalRecover:true}};
let previous=[],losePublish=false,requestCount=0,downloadName='';
const writes=[], journalWrites=[];
const archive={schemaVersion:1,project:'local-project',exportedBy:'journal-owner',eventsSha256:'c'.repeat(64),events:[{actor:'owner',command:{test:'not for display'}}]};
const expectedSha='d'.repeat(64);
const backup=()=>({schemaVersion:1,project:'local-project',generation:state.generation,sha256:'a'.repeat(64),routes:state.published});
globalThis.fetch=async (input,opts={})=>{

  const journal='/api/forward-local/v1/control-journal';
  if(String(input).startsWith(journal)){
    const action=input.slice(journal.length);
    if(action==='/backup')return Response.json(archive);
    const body=JSON.parse(opts.body);journalWrites.push(action);
    if(JSON.stringify(body.archive)!==JSON.stringify(archive))return Response.json({}, {status:422});
    if(action==='/preview')return Response.json({schemaVersion:1,sha256:expectedSha,commands:'1',unknownInterlocks:'1',active:false});
    if(action==='/recover'&&body.expectedSha256===expectedSha&&body.confirmation==='仅恢复历史')
      return Response.json({schemaVersion:1,archivedCount:'1',active:false});
    return Response.json({}, {status:422});
  }
  const prefix='/api/forward-local/v1/control-routes';
  if(!String(input).startsWith(prefix))throw Error('Unexpected non-fixture route');
  requestCount++;
  const path=input.slice(prefix.length);
  if(path==='/backup')return Response.json(backup());
  if(!path)return Response.json(state);
  const body=JSON.parse(opts.body);writes.push(path);
  if(body.schemaVersion!==1||body.expectedGeneration!==state.generation||body.draftSha256!==state.draftSha256)
    return Response.json({code:'CONFLICT'},{status:409});
  if(path==='/publish'){
    previous=state.published;state.published=state.draft;state.draft=null;state.draftSha256='';
    state.generation=String(BigInt(state.generation)+1n);
    if(losePublish)throw Error('Mock response loss');
  }else{
    state.draft=path==='/draft'?body.routes:path==='/import'?body.package.routes:previous;
    state.draftSha256='b'.repeat(64);
  }
  return Response.json(state);
};
document.addEventListener('click',event=>{
  if(event.target.matches('a[download]')){downloadName=event.target.download;event.preventDefault();}
});

const context={localForward:true,actorUserId:'fixture',csrfToken:'fixture-token',epoch:1};
createRoot(document.querySelector('#app')).render(<div className="pc-app-shell"><LocalControlRoutePanel context={context} onClose={()=>{}}/></div>);
const pause=()=>new Promise(resolve=>setTimeout(resolve,30));
async function until(check,message){
  for(let attempt=0;attempt<100;attempt++){const result=check();if(result)return result;await pause();}
  throw Error(message);
}
const panel=()=>[...document.querySelectorAll('dialog[open]')].at(-1);
const button=(label,root=panel())=>[...(root?.querySelectorAll('button')||[])].find(b=>b.textContent.trim()===label);
async function click(label){const item=await until(()=>{const b=button(label);return b&&!b.disabled&&b;},`button unavailable: ${label}`);item.click();await pause();}
const check=(condition,message)=>{if(!condition)throw Error(message);};
function change(control,value){
  const prototype=control instanceof HTMLSelectElement?HTMLSelectElement.prototype:HTMLInputElement.prototype;
  Object.getOwnPropertyDescriptor(prototype,'value').set.call(control,value);
  control.dispatchEvent(new Event(control instanceof HTMLSelectElement?'change':'input',{bubbles:true}));
}

const result=document.querySelector('#result');
try{
  await click('草稿（0）');
  await click('添加控制路由');
  const input=[...document.querySelectorAll('.fcr-fields input')];
  ['master-sim','point-sim','1','21'].forEach((value,index)=>change(input[index],value));
  change(document.querySelector('.fcr-fields select'),'action-1');
  await click('确认本条修改');
  await click('保存草稿');
  await until(()=>document.body.textContent.includes('草稿已保存，尚未发布。'),'draft not saved');
  check(state.published.length===0&&writes.join() === '/draft','draft automatically released');
  await click('发布草稿');
  check(writes.length===1,'publish before confirmation');
  await click('确认发布');
  await until(()=>document.body.textContent.includes('已发布控制路由，未投运。'),'publish not confirmed');
  check(state.generation==='1'&&state.published[0].ioa===21,'incorrect published data');
  await click('导出已发布备份');
  await until(()=>downloadName==='control-routes-1.json','backup not downloaded');
  await click('草稿（1）');
  await click('生成回退草稿');
  await click('生成回退草稿');
  await until(()=>document.body.textContent.includes('回退草稿已生成'),'rollback missing');
  check(state.published.length===1&&state.draft.length===0,'rollback directly changed published routes');
  const file=new File([JSON.stringify(backup())],'fixture.json',{type:'application/json'});
  const transfer=new DataTransfer();transfer.items.add(file);
  const picker=document.querySelector('input[type=file]');
  picker.files=transfer.files;picker.dispatchEvent(new Event('change',{bubbles:true}));
  await click('确认生成草稿');
  await until(()=>document.body.textContent.includes('导入草稿已生成'),'import missing');
  check(state.generation==='1'&&state.draft.length===1,'import automatically released');
  losePublish=true;
  await click('发布草稿');await click('确认发布');
  await until(()=>document.body.textContent.includes('修改结果未知'),'lost write not marked uncertain');
  check(button('发布草稿').disabled,'write still allowed after lost result');
  await click('重新读取');
  await until(()=>document.body.textContent.includes('发布代次 2'),'latest version not reconciled');
  check(writes.filter(action=>action==='/publish').length===2,'write replayed on reread');
  check(![...document.querySelectorAll('button')].some(b=>/^(开启控制|投运|执行|下发)$/.test(b.textContent)),'unsafe control button');
  await click('控制日志备份与恢复');
  await click('导出控制日志');
  await until(()=>downloadName==='forward-control-journal.json','journal backup not downloaded');
  const journalFile=new File([JSON.stringify(archive)],'journal-fixture.json',{type:'application/json'});
  const journalTransfer=new DataTransfer();journalTransfer.items.add(journalFile);
  const journalPicker=panel().querySelector('input[type=file]');
  journalPicker.files=journalTransfer.files;journalPicker.dispatchEvent(new Event('change',{bubbles:true}));
  await until(()=>button('确认仅恢复历史'),'journal preview missing');
  check(button('确认仅恢复历史').disabled,'archive could be recovered without confirmation');
  check(!panel().textContent.includes('not for display'),'journal payload displayed to the operator');
  check(journalWrites.join()==='/preview','preview mutated journal');
  panel().querySelector('input[type=checkbox]').click();
  await click('确认仅恢复历史');
  await until(()=>panel().textContent.includes('已归档 1 条命令'),'recovery result missing');
  check(journalWrites.join()==='/preview,/recover','journal recovery not tied to one preview');
  await click('返回控制路由');
  result.dataset.status='passed';result.textContent=`PASS: ${requestCount} scoped route requests; ${writes.join(', ')}; journal ${journalWrites.join(', ')}`;
}catch(error){result.dataset.status='failed';result.textContent=`FAIL: ${error.message}`;}
