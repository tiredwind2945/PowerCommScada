import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {ForwardPointSelection} from '../features/forwarding/ForwardPointSelection.jsx';
import {PublishedForwardPointSelection} from '../features/forwarding/PublishedForwardPointSelection.jsx';
import '../shared/ui/point-maintenance.css';
import '../workspaces/engineering/engineering.css';
import '../workspaces/engineering/project-setup.css';
import '../app/app-shell.css';
import '../app/technology-blue-theme.css';
import '../shared/ui/controls.css';
const destination={destinationId:'sample',nodeId:'node',protocol:'iec104Server',iec104Server:{commonAddress:1}};
const targets=[{targetId:'t-switch',pointId:'P-SWITCH',pointName:'样例开关',nodeId:'node',action:'close'},
  {targetId:'t-temperature',pointId:'P-TEMP',pointName:'样例温度',nodeId:'node',action:'setpoint',unit:'°C'}];
const routes=targets.map((t,i)=>({ioa:i+10,ca:1,target:t.targetId,peer:'fixture',point:t.pointId,action:t.action,enabled:false,unit:t.unit||''}));
const mappings=targets.map((t,i)=>({ioa:i+10,destinationId:destination.destinationId,targetId:t.targetId,action:t.action}));
const pointNames=new Map(targets.map(t=>[t.pointId,t.pointName]));
const localContext={actorUserId:'fixture',csrfToken:'fixture',localForward:true};
const routeVersion={project:'local-project',revision:'r1',sourceGeneration:'3'};
const localSnapshot={schemaVersion:1,available:true,active:false,generation:'1',project:'local-project',targetRevision:'r1',draftSha256:'',
  targets:targets.map(t=>({...t,equipmentId:'equipment',revision:'r1',sourceGeneration:'3',unit:t.unit||''})),
  published:routes.map(row=>({...row,...routeVersion})),draft:null,permissions:{edit:true,publish:true,export:false,import:false,rollback:false}};
const sourceClient={sourcePage:async()=>({revisionRowVersion:'fixture',points:targets.map(t=>({id:t.pointId,name:t.pointName}))})};
const published={projectId:'fixture',mappings:[],iec104Ranges:[],controlPoints:targets.map(t=>({...t,pointId:undefined})),controlMappings:mappings};
const result=document.createElement('output');result.id='result';
document.body.append(result);
const requests=[];
globalThis.fetch=async(input,init)=>{
  requests.push([String(input),init?.method||'GET']);
  if(String(input)==='/api/forward-local/v1/control-routes'&&(!init?.method||init.method==='GET'))return Response.json(localSnapshot);
  throw Error('Fixture denied unexpected real server request');
};
function Fixture(){
  const [kind,setKind]=useState('control'),[workspace,setWorkspace]=useState(0),[draft,setDraft]=useState(mappings);
  React.useEffect(()=>{fixtureState={setWorkspace,setKind};},[setWorkspace,setKind]);
  const business=['forward','auxiliary','central','auxiliary','forward','central'][workspace];
  const local=business==='forward',editable=workspace<3;
  return <main className="pc-app-shell" data-business={business}><section className="pc-workspace-main project-setup">
    {workspace!==3?<ForwardPointSelection key={workspace} selected={destination} mappings={[]} client={sourceClient}
      page={{revisionRowVersion:'fixture'}} visible editable={editable} localForward={local} controlScopeEditable={editable}
      controlContext={{...localContext,business,localForward:local}}
      forwardKind={kind} onForwardKindChange={setKind} controlPoints={targets} controlMappings={draft}
      pointNames={pointNames} onControlMappings={setDraft}/>:
      <PublishedForwardPointSelection selected={destination} configuration={published}
        revisionId="fixture" kind={kind} onKindChange={setKind}/>}</section></main>;
}
function check(value,message){if(!value)throw Error(message);}
async function until(predicate,message){
  for(let i=0;i<180;i++){const found=predicate();if(found)return found;await new Promise(r=>setTimeout(r,25));}
  throw Error(message);
}
let fixtureState=null;
createRoot(document.getElementById('root')).render(<Fixture/>);
try{
  await until(()=>fixtureState,'fixture did not render');
  const headers=['序号','下游控制点','动作','上级公共地址 / 命令点号','上级下令方式','配置状态'];
  for(const workspace of [0,1,2,3,4,5]){
    fixtureState.setWorkspace(workspace);fixtureState.setKind('control');
    const local=workspace===0||workspace===4;
    const editable=workspace<3;
    for(const kind of ['control','setpoint']){
      if(workspace===3&&kind==='setpoint'){
        const tab=await until(()=>[...document.querySelectorAll('[role=tab]')].find(el=>el.textContent==='遥控'&&el.getAttribute('aria-selected')==='true'),'missing selected 遥控 tab');
        tab.focus();tab.dispatchEvent(new KeyboardEvent('keydown',{key:'ArrowRight',bubbles:true}));
        await until(()=>document.activeElement?.textContent==='遥调'&&document.activeElement?.getAttribute('aria-selected')==='true','keyboard did not select 遥调');
      }else fixtureState.setKind(kind);
      await until(()=>document.querySelector('.fcr-table tbody')?.textContent.includes(kind==='control'?'10':'11'),'expected scoped fixture row missing');
      const actual=[...document.querySelectorAll('.fcr-table th')].map(h=>h.textContent);
      check(JSON.stringify(actual)===JSON.stringify(editable?[...headers,'操作']:headers),'shared table headings or action column mismatch');
      check(![...document.querySelectorAll('.fps-maintenance button')].some(b=>['重新读取','刷新','重试'].includes(b.textContent.trim())),
        'Duplicate refresh or retry in healthy forwarding point maintenance');
      const mode=document.querySelector('.fcr-table tbody tr').children[4].textContent;
      check(mode===(local?'预置后执行':'—'),'effective mode column mismatch');
      check(!document.querySelector('.fcr-table tbody select'),'Execution mode became a per-point field');
      const modeToolbar=document.querySelector('.eg-point-toolbar .icm-status');
      check(modeToolbar?.textContent.includes('主站下令'),'Missing common toolbar mode status');
      check(local||modeToolbar.textContent.includes('工程映射'),'Managed upstream overstates execution capability');
      const modeAction=modeToolbar.querySelector('button');
      check((!!modeAction&&!modeAction.disabled)===(local&&editable),'Upstream mode editor escaped scope or permission');
      const edit=[...document.querySelectorAll('.fcr-table button')].find(button=>button.textContent==='编辑');
      if(!editable){check(!edit,'read-only table offers edit');continue;}
      check(edit&&!edit.disabled,'editable fixture missing edit');edit.click();
      await until(()=>document.querySelector('dialog[open].ps-point-editor'),'shared edit drawer missing');
      [...document.querySelector('dialog[open]').querySelectorAll('button')].find(b=>b.textContent==='取消').click();
      await until(()=>!document.querySelector('dialog[open]'),'shared edit drawer did not close');
    }
  }
  check(requests.every(([path,method])=>path!=='/api/forward-local/v1/control-routes'||method==='GET'),
    'Viewing or cancelling issued a forwarding mutation');
  result.dataset.status='passed';result.textContent='PASS: shared table, editor drawers and published keyboard tabs';
}catch(error){result.dataset.status='failed';result.textContent='FAIL: '+error.message;}
