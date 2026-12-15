// Standalone loopback mock fixture; never calls the running service.
import React from 'react';
import {createRoot} from 'react-dom/client';
import {ForwardingEditor} from '../features/forwarding/ForwardingEditor.jsx';
import '../workspaces/engineering/engineering.css';
import '../shared/ui/controls.css';

const target={targetId:'action-1',equipmentId:'simulated-device',pointId:'out',action:'close',revision:'r1',sourceGeneration:'6',unit:''};
const setpoint={...target,targetId:'setpoint-1',pointId:'setpoint-point',action:'setpoint',unit:'kV'};
const remote={...target,targetId:'other-action',pointId:'other-destination-point'};
const unrelated=(t,ca)=>({ca,ioa:35,peer:'master-sim',point:t.pointId==='setpoint-point'?'remote-setpoint':'remote-other',
  target:t.targetId,enabled:ca===1,project:'local-project',revision:'r1',sourceGeneration:'6',action:t.action,unit:t.unit});
const kept=[unrelated(setpoint,1),unrelated(remote,2)];
const state={schemaVersion:1,available:true,active:false,generation:'0',draftSha256:'',published:kept,draft:null,targets:[target,setpoint,remote],
  project:'local-project',targetRevision:'r1',permissions:{edit:true,publish:true,export:true,import:true,rollback:true,journalExport:true,journalRecover:true}};
let previous=[],losePublish=false,requestCount=0,downloadName='';
const writes=[], journalWrites=[];
const archive={schemaVersion:1,project:'local-project',exportedBy:'journal-owner',eventsSha256:'c'.repeat(64),events:[{actor:'owner',command:{test:'not for display'}}]};
const expectedSha='d'.repeat(64);
const backup=()=>({schemaVersion:1,project:'local-project',generation:state.generation,sha256:'a'.repeat(64),routes:state.published});
globalThis.fetch=async (input,opts={})=>{
  const pathName=String(input).split('?')[0];
  const local='/api/forward-local/v1/';
  const receipt={schemaVersion:1,ok:true,generation:'6',sha256:'a'.repeat(64),runtimeState:'running'};
  if(pathName===local+'directory')return Response.json({...receipt,configuration:{
    ...forwarding,points:[],mappings:[],mappingCounts:{d1:2,d2:0}}});
  if(pathName===local+'selection')return Response.json({...receipt,configuration:forwarding});
  if(pathName===local+'catalog')return Response.json({...receipt,catalog:{points:forwarding.points,count:2,pageNumber:1}});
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
    if(body.activationPolicy!=='local104OnActivation')return Response.json({code:'MISSING_POLICY'},{status:400});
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

const context={localForward:true,business:'forward',visible:true,editable:true,projectId:'local-project',revisionId:'local-config',
  actorUserId:'fixture',csrfToken:'fixture-token',epoch:1,onError:message=>{document.body.dataset.fixtureError=message;}};
const forwarding={schemaVersion:1,channels:[{id:'c1',name:'测试采集通道',enabled:true,protocol:'iec104',address:'127.0.0.1',port:2404,commonAddress:1}],
  points:[{id:'signal-1',channelId:'c1',name:'模拟遥信',enabled:true,type:'single_point',address:31,typeId:1},
    {id:'measurement-1',channelId:'c1',name:'模拟遥测',enabled:true,type:'analog',address:51,typeId:13,unit:'kV'}],
  destinations:[{id:'d1',name:'测试转发目标',enabled:true,protocol:'iec104Server',address:'127.0.0.1',port:2405,commonAddress:1},
    {id:'d2',name:'第二个转发目标',enabled:true,protocol:'iec104Server',address:'127.0.0.1',port:2406,commonAddress:2}],
  mappings:[{id:'m1',pointId:'signal-1',destinationId:'d1',address:41,typeId:1,enabled:true},
    {id:'m2',pointId:'measurement-1',destinationId:'d1',address:61,typeId:13,enabled:true}]};
createRoot(document.querySelector('#app')).render(<div className="pc-app-shell"><ForwardingEditor context={context}/></div>);
const pause=()=>new Promise(resolve=>setTimeout(resolve,30));
async function until(check,message){
  for(let attempt=0;attempt<100;attempt++){const result=check();if(result)return result;await pause();}
  throw Error(message);
}
const panel=()=>[...document.querySelectorAll('dialog[open]')].at(-1)||document.querySelector('#app');
const button=(label,root=panel())=>[...(root?.querySelectorAll('button')||[])].find(b=>b.textContent.trim()===label);
async function click(label){const item=await until(()=>{const b=button(label);return b&&!b.disabled&&b.getAttribute('aria-disabled')!=='true'&&b;},`button unavailable: ${label}`);item.click();await pause();}
const check=(condition,message)=>{if(!condition)throw Error(message);};
function change(control,value){
  const prototype=control instanceof HTMLSelectElement?HTMLSelectElement.prototype:HTMLInputElement.prototype;
  Object.getOwnPropertyDescriptor(prototype,'value').set.call(control,value);
  control.dispatchEvent(new Event(control instanceof HTMLSelectElement?'change':'input',{bubbles:true}));
}

const result=document.querySelector('#result');
try{
  await until(()=>document.body.textContent.includes('测试转发目标'),'main forwarding configuration did not load');
  check(!button('控制路由'),'standalone control entry still visible');
  await click('转发点维护');
  await until(()=>document.querySelector('tbody')?.textContent.includes('模拟遥信'),'signal row missing');
  check(document.querySelector('[aria-label="选择转发目标"]'),'left-side forwarding destination list missing');
  check([...document.querySelectorAll('[role=tab]')].map(tab=>tab.textContent.trim()).join()==='遥信,遥测,遥控,遥调','wrong four tabs');
  await click('遥测');
  await until(()=>document.querySelector('tbody')?.textContent.includes('模拟遥测'),'measurement row missing');
  check(!document.querySelector('tbody').textContent.includes('模拟遥信'),'signal leaked into measurement');
  await click('遥调');
  await until(()=>document.querySelector('tbody')?.textContent.includes('setpoint-point'),'setpoint row missing');
  check(!document.querySelector('tbody').textContent.includes('other-destination'),'other CA leaked into setpoint');
  await click('遥控');
  await until(()=>document.body.textContent.includes('暂无遥控点'),'no empty control tab');
  check(!document.querySelector('dialog[open]'),'control table is not inline');
  await click('第二个转发目标');
  await until(()=>document.querySelector('tbody')?.textContent.includes('other-destination-point'),'control table not filtered by destination');
  await click('测试转发目标');
  await until(()=>document.body.textContent.includes('暂无遥控点'),'other destination leaked into selected target');
  await click('草稿（0）');
  await click('添加遥控点');
  check(button('遥调').getAttribute('aria-disabled')==='true','tab can discard a control edit');
  const input=[...document.querySelectorAll('.fcr-fields input')];
  check(input[2].readOnly&&input[2].value==='1','CA not pinned to target');
  change(input[0],'master-sim');change(input[1],'point-sim');change(input[3],'21');
  change(document.querySelector('.fcr-fields select'),'action-1');
  await click('确认本条修改');
  await click('保存草稿');
  await until(()=>document.body.textContent.includes('草稿已保存，尚未发布。'),'draft not saved');
  check(state.published.length===2&&writes.join() === '/draft','draft automatically released');
  check(kept.every(row=>state.draft.some(saved=>saved.target===row.target)),'draft lost rows from another tab or CA');
  await click('发布草稿');
  check(writes.length===1,'publish before confirmation');
  await click('确认发布');
  await until(()=>document.body.textContent.includes('遥控遥调配置已发布'),'publish not confirmed');
  check(state.generation==='1'&&state.published.some(row=>row.ioa===21),'incorrect published data');
  await click('导出已发布备份');
  await until(()=>downloadName==='control-routes-1.json','backup not downloaded');
  await click('草稿（1）');
  await click('生成回退草稿');
  await click('生成回退草稿');
  await until(()=>document.body.textContent.includes('回退草稿已生成'),'rollback missing');
  check(state.published.length===3&&state.draft.length===2,'rollback directly changed published routes');
  const file=new File([JSON.stringify(backup())],'fixture.json',{type:'application/json'});
  const transfer=new DataTransfer();transfer.items.add(file);
  const picker=document.querySelector('input[type=file]');
  picker.files=transfer.files;picker.dispatchEvent(new Event('change',{bubbles:true}));
  await click('确认生成草稿');
  await until(()=>document.body.textContent.includes('导入草稿已生成'),'import missing');
  check(state.generation==='1'&&state.draft.length===3,'import automatically released');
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
  await click('返回点表');
  result.dataset.status='passed';result.textContent=`PASS: ${requestCount} scoped route requests; ${writes.join(', ')}; journal ${journalWrites.join(', ')}`;
}catch(error){result.dataset.status='failed';result.textContent=`FAIL: ${error.message}${document.body.dataset.fixtureError?' · '+document.body.dataset.fixtureError:''}`;}
