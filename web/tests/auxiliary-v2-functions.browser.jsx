// Actual production React components, with explicitly isolated in-memory HTTP.
// No request from this fixture can reach a backend or a physical device.
import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {AuxiliaryView} from '../features/auxiliary/AuxiliaryView.jsx';
import {AuxiliaryBusinessFrame} from '../features/auxiliary/v2/AuxiliaryBusinessFrame.jsx';
import {AuxiliaryControlEditor} from '../features/auxiliary/v2/AuxiliaryControlEditor.jsx';
import {cardTemplateCatalog} from '../features/equipment/card-template-model.mjs';
import {createDirectory,validateDirectory} from '../features/equipment/model.mjs';
import {validateCommand,validateTargetSet} from '../features/control/model.mjs';
import {invalidateChangedAuthority} from '../shared/lifecycle/authority-events.mjs';

const directory={...createDirectory('v2-functions'),stations:[{stationId:'station',name:'隔离验证站',code:'S',description:''}]},points=[],readings={};
for(const [id,typeId,name] of [['light-a','light','主控室照明'],['light-b','light','走廊照明'],['air','air','主控室空调'],['door','door','入口门禁']]){
 const type=cardTemplateCatalog.find(type=>type.id===typeId&&type.version===2);
 const slots=type.roles.map(role=>({slotId:role.id,name:role.name,unit:role.unit,required:!!role.required,allowedPointTypes:[role.type==='analog'?'analog':'single_point']}));
 const pointBindings=type.roles.map(role=>{
  const pointId=id+'.'+role.id;
  points.push({pointId,metadataRevisionId:'r',sourceStatus:'active',canReadRealtime:true,sources:[{nodeId:'node',channelId:'channel',bindingId:pointId,enabled:true}]});
  readings[JSON.stringify(['node',pointId])]={confirmed:true,state:{availability:'current',configRevision:'r',point:{value:role.type==='analog'?{kind:'float64',value:24}:{kind:'singlePoint',value:role.id==='remote'},quality:{validity:'good',freshness:'fresh',test:false,substituted:false},sourceTime:{seconds:'1795586400',nanos:0},receivedTime:{seconds:'1795586400',nanos:0}}}};
  return {bindingId:id+'.slot.'+role.id,slotId:role.id,pointId};
 });
 directory.equipment.push({equipmentId:id,stationId:'station',areaId:'',name,category:type.category,code:id,description:'隔离内存夹具',configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots,pointBindings,cardTemplate:{schemaVersion:1,templateId:typeId,version:2,roles:type.roles.map(role=>({roleId:role.id,slotId:role.id,...(role.type==='singlePoint'?{activeValue:true}:{})}))}});
}
if(validateDirectory(directory).length)throw new Error(validateDirectory(directory).join('；'));
const target=(id,equipmentId,action,parameterType='none')=>({targetId:id,equipmentId,nodeId:'node',pointId:equipmentId+'.'+(equipmentId==='air'?'running':equipmentId==='door'?'open':'state'),targetBindingId:equipmentId+'.source',action,parameterType,minimum:parameterType==='none'?'':'16',maximum:parameterType==='none'?'':'30',approvalRequired:false,configRevision:'r',sourceGeneration:'1',enabled:true,executionMode:'simulation'});
const targets=[target('light-a-off','light-a','open'),target('light-a-on','light-a','close'),target('light-b-off','light-b','open'),target('light-b-on','light-b','close'),target('air-stop','air','stop'),target('air-start','air','start'),target('air-setpoint','air','setpoint','decimal'),target('door-close','door','close'),target('door-open','door','open')];
const scene=(id,name,ids)=>({sceneId:id,name,enabled:true,steps:ids.map(targetId=>({targetId,parameter:{type:'none',value:''}}))});
const scenes=[scene('lights-on','工作照明',['light-a-on','light-b-on']),scene('lights-off','关闭照明',['light-a-off','light-b-off'])];
const targetSet={schemaVersion:1,projectId:directory.projectId,revisionId:'r',rowVersion:'1',revisionRowVersion:'1',targets,scenes};
let draftSet={...structuredClone(targetSet),revisionId:'draft',targets:targets.map(target=>({...target,configRevision:'draft'}))};
const commands=[],operations=new Map(),writes=[];let enabled=true,denied=false,loseResponse=false,wrongRevision=false,notify=()=>{};
const response=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}});
function createCommand(input,target){
 const now=new Date().toISOString(),command={schemaVersion:1,projectId:directory.projectId,commandId:input.commandId,idempotencyKey:input.commandId,target,parameter:input.parameter,actor:{actorId:'fixture-user',authzVersion:'1'},approver:{actorId:'',authzVersion:'0'},requestSha256:'a'.repeat(64),deadline:input.deadline,createdAt:now,updatedAt:now,approvedAt:null,executionGeneration:'1',rowVersion:'1',status:'protocol_completed',reasonCode:'CONTROL_SIMULATION_COMPLETED',archived:false,availableActions:['control.read']};
 if(!validateCommand(command,directory.projectId,input.commandId))throw new Error('Invalid fixture command');
 commands.unshift(command);return command;
}
globalThis.fetch=async(input,options={})=>{
 const url=new URL(input,location.origin),method=options.method||'GET';
 if(!url.pathname.startsWith('/api/'))return response({message:'夹具不提供此资源'},404);
 if(denied)return response({code:'CONTROL_FORBIDDEN',message:'隔离夹具：当前授权已撤销'},403);
 if(url.pathname==='/api/v1/control/published-targets')return response({schemaVersion:1,enabled,simulationOnly:true,targetSet:{...targetSet,revisionId:wrongRevision?'other':'r',targets:targets.map(target=>({...target,configRevision:wrongRevision?'other':'r'}))},runtime:targets.map(target=>({targetId:target.targetId,current:true,configRevision:wrongRevision?'other':'r',sourceGeneration:'1',executionGeneration:'1',reasonCode:'',availableActions:['control.read','control.request']}))});
 if(url.pathname==='/api/v1/control/targets'&&method==='GET')return response({schemaVersion:1,targetSet:draftSet});
 if(url.pathname==='/api/v1/equipment/draft')return response({schemaVersion:1,projectId:directory.projectId,revisionId:'draft',revisionRowVersion:draftSet.revisionRowVersion,rowVersion:'1',directory});
 if(url.pathname==='/api/v1/control/target-operations')return operations.has(url.searchParams.get('operationId'))?response({schemaVersion:1,targetSet:operations.get(url.searchParams.get('operationId'))}):response({message:'尚无回执'},404);
 if(url.pathname==='/api/v1/control/commands'&&method==='GET'){
  const id=url.searchParams.get('commandId');return id&&!commands.some(command=>command.commandId===id)?response({message:'尚无原命令'},404):response({schemaVersion:1,commands:id?commands.filter(command=>command.commandId===id):commands});
 }
 if(url.pathname==='/api/v1/realtime/points/latest')return response({schemaVersion:1,projectId:directory.projectId,nodeId:'node',configRevision:'r',availability:'current',point:{pointId:url.searchParams.get('pointId'),sequence:'1',value:{kind:'singlePoint',value:false},quality:{validity:'good',freshness:'fresh',test:false,substituted:false},sourceTime:null,receivedTime:{seconds:'1795586400',nanos:0}}});
 if(method==='POST'||method==='PUT'){
  const body=JSON.parse(options.body);let result;
  if(url.pathname==='/api/v1/control/targets'){
   if(!validateTargetSet(body.targetSet,directory.projectId,'draft'))return response({message:'场景配置无效'},400);
   if(body.expectedRowVersion!==draftSet.rowVersion||body.expectedRevisionRowVersion!==draftSet.revisionRowVersion)return response({message:'并发版本冲突'},409);
   draftSet={...body.targetSet,rowVersion:String(BigInt(draftSet.rowVersion)+1n),revisionRowVersion:String(BigInt(draftSet.revisionRowVersion)+1n)};operations.set(body.operationId,structuredClone(draftSet));result={schemaVersion:1,targetSet:draftSet};
  }else if(url.pathname==='/api/v1/control/commands'){
   if(!enabled)return response({message:'控制未开启'},409);const selected=targets.find(target=>target.targetId===body.targetId);result={schemaVersion:1,command:createCommand(body,selected)};
  }else if(url.pathname==='/api/v1/control/scene-step'){
   const scene=scenes.find(scene=>scene.sceneId===body.sceneId),step=scene?.steps[body.stepIndex];if(!enabled||!step)return response({message:'场景不可执行'},409);
   result={schemaVersion:1,command:createCommand({commandId:`s.${scene.sceneId}.${body.runId}.${body.stepIndex}`,parameter:step.parameter,deadline:body.deadline},targets.find(target=>target.targetId===step.targetId))};
  }else return response({message:'隔离夹具拒绝未声明写入'},404);
  writes.push({path:url.pathname,...body});notify();if(loseResponse){loseResponse=false;return response({message:'隔离夹具：已受理但响应丢失'},503);}return response(result);
 }
 return response({message:'隔离夹具：未提供此只读资源'},404);
};
const context={business:'auxiliary',visible:true,editable:true,projectId:directory.projectId,revisionId:'draft',actorUserId:'fixture-user',csrfToken:'fixture-csrf',workspaces:[{entryPath:'/ops'},{entryPath:'/engineering'}]};
function App(){
 const [path,setPath]=useState('/ops'),[section,setSection]=useState('lighting'),[counter,setCounter]=useState(0),[pending,setPending]=useState(false),[refresh,setRefresh]=useState(0);
 notify=()=>setCounter(value=>value+1);
 return <><div style={{height:90,display:'flex',gap:8,alignItems:'center',flexWrap:'wrap',background:'#fff',position:'relative',zIndex:200}}><strong>隔离 HTTP · 仅内存</strong><button onClick={()=>{setPath('/ops');setRefresh(value=>value+1);}}>返回运行</button><button disabled={pending} onClick={()=>{setPath('/engineering');setSection('lighting');}}>照明配置</button><button disabled={pending} onClick={()=>{setPath('/engineering');setSection('actions');}}>控制目标</button><button onClick={()=>{loseResponse=true;}}>丢失下次写入响应</button><button onClick={()=>{enabled=!enabled;setRefresh(value=>value+1);}}>切换控制能力</button><button onClick={()=>{denied=!denied;invalidateChangedAuthority('SCOPE_CHANGED');setRefresh(value=>value+1);}}>切换撤权</button><button onClick={()=>{wrongRevision=!wrongRevision;setRefresh(value=>value+1);}}>切换修订不符</button><output id="fixture-writes" aria-label="隔离写入记录">{JSON.stringify(writes.map(write=>({path:write.path,targetId:write.targetId,parameter:write.parameter,sceneId:write.sceneId,stepIndex:write.stepIndex,operationId:write.operationId,scenes:write.targetSet?.scenes})))}</output></div>
  <AuxiliaryBusinessFrame context={context} path={path} state={{engineeringView:'control',controlSection:section,pending,navigation:{control:{disabled:pending,hidden:false}}}} onAction={action=>{if(pending)return;setPath('/'+action.workspace);setSection(action.controlSection||'actions');}}>
   {path==='/ops'?<AuxiliaryView directory={directory} points={points} readings={readings} alarms={[]} revisionId="r" refreshVersion={refresh} embeddedShell controlContext={{...context,revisionId:'r',refreshVersion:refresh}} onOpenEngineering={reference=>{setPath('/engineering');setSection(reference.controlSection||'actions');}}/>:<AuxiliaryControlEditor context={{...context,controlSection:section,onPendingChange:setPending,onChanged:()=>setCounter(value=>value+1)}}/>}
  </AuxiliaryBusinessFrame><span hidden>{counter}</span></>;
}
createRoot(document.getElementById('root')).render(<App/>);
