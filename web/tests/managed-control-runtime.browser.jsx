import React from 'react';
import {createRoot} from 'react-dom/client';
import {flushSync} from 'react-dom';
import {ControlRuntime} from '../features/control/ControlRuntime.jsx';
import '../app/app-shell.css';
import '../app/technology-blue-theme.css';

const projectId='test-project',revisionId='test-revision',equipmentId='test-temperature';
const target={
  targetId:'setpoint-ti50',equipmentId,nodeId:'test-node',pointId:'test-anchor',targetBindingId:'test-anchor-binding',
  action:'setpoint',parameterType:'decimal',minimum:'16',maximum:'30',approvalRequired:true,configRevision:revisionId,
  sourceGeneration:'3',enabled:true,executionMode:'protocol',
  operation:{name:'模拟温度设定',unit:'degC',step:'0.5',choices:[],maximumAgeMillis:30000},
  protocolControl:{schemaVersion:2,kind:'iec104Typed',channelId:'test-input',commonAddress:1,ioa:100,selectBeforeExecute:false,
    typeId:50,valueSource:'parameter',value:'',scale:'1',offset:'0'},
  feedback:{pointId:'test-feedback',bindingId:'test-feedback-binding',sourceGeneration:'3',timeoutMillis:5000,
    predicate:{kind:'range',value:'',minimum:'0.1',maximum:'0.1'},expectedSource:'parameter'},
};
const targetSet={schemaVersion:2,projectId,revisionId,rowVersion:'1',revisionRowVersion:'2',targets:[target],scenes:[]};
const requester={actorId:'test-requester',authzVersion:'1'};
const reviewer={actorId:'test-reviewer',authzVersion:'1'};
const now=()=>new Date().toISOString();
const mutations=[];
let command,ready=false,actor=requester,mode='auxiliary';
const capabilities={protocolScenes:false,automaticProtocolScenes:false,investigation:false,release:false,
  typedProtocol:true,managedDirect:true};
const runtime=()=>({targetId:target.targetId,availableActions:actor===requester?['control.read','control.request']:['control.read','control.approve'],
  current:ready&&actor===requester,configRevision:revisionId,sourceGeneration:'3',executionGeneration:'7',
  reasonCode:ready?(actor===requester?'':'CONTROL_FORBIDDEN'):'CONTROL_PROTOCOL_UNSUPPORTED'});
globalThis.fetch=async(input,options={})=>{
  const url=new URL(input,location.href),path=url.pathname,method=options.method||'GET';
  if(url.searchParams.has('projectId')&&url.searchParams.get('projectId')!==projectId)throw Error('超出测试工程');
  if(path==='/api/v1/control/published-targets')
    return Response.json({schemaVersion:4,capabilities:{...capabilities,typedProtocol:ready,managedDirect:ready},enabled:true,simulationOnly:false,targetSet,runtime:[runtime()]});
  if(path==='/api/v1/realtime/points/latest')return Response.json({code:'NO_TEST_DISPLAY'},{status:404});
  if(path==='/api/v1/control/commands'&&method==='GET')
    return Response.json({schemaVersion:1,commands:command?[{...command,availableActions:actor===reviewer?['control.read','control.approve']:['control.read','control.cancel']}]:[]});
  if(path==='/api/v1/control/commands'&&method==='POST'){
    if(!ready||actor!==requester)throw Error('请求不应走到此处');
    const body=JSON.parse(options.body);mutations.push({path,body});
    command={schemaVersion:2,projectId,commandId:body.commandId,idempotencyKey:body.idempotencyKey,target,
      parameter:body.parameter,actor:requester,approver:{actorId:'',authzVersion:'0'},requestSha256:'a'.repeat(64),
      deadline:body.deadline,createdAt:now(),updatedAt:now(),approvedAt:'',executionGeneration:'0',rowVersion:'1',
      status:'awaiting_approval',reasonCode:'',archived:false,availableActions:['control.read','control.cancel'],
      wireValue:{typeId:50,engineeringValue:'22.5',protocolValue:'22.5',encodedHex:'0000b441'}};
    return Response.json({schemaVersion:1,command});
  }
  if(path==='/api/v1/control/approve'&&method==='POST'){
    if(actor!==reviewer)throw Error('发起人不能审批');
    const body=JSON.parse(options.body);mutations.push({path,body});
    const armedAt=now();
    command={...command,approver:reviewer,approvedAt:armedAt,updatedAt:armedAt,rowVersion:'3',executionGeneration:'7',
      status:'sent',reasonCode:'CONTROL_FEEDBACK_PENDING',availableActions:['control.read'],
      feedbackEvidence:{armedAt,protocolCompletedAt:armedAt,deadline:new Date(Date.parse(armedAt)+5000).toISOString(),
        streamId:'test-stream',baselineSeconds:String(Math.floor(Date.parse(armedAt)/1000)),baselineNanos:0,sample:{}}};
    return Response.json({schemaVersion:1,command});
  }
  throw Error('Unexpected isolated request: '+method+' '+path);
};
const root=createRoot(document.querySelector('#root')),result=document.querySelector('#result');
const input=()=>document.querySelector('.pc-control-fields input:not([readonly])');
const button=(label,exact=true)=>[...document.querySelectorAll('button')].find(b=>exact?b.textContent.trim()===label:b.textContent.includes(label));
const check=(condition,description)=>{if(!condition)throw Error(description);};
async function waitFor(pick,description){
  for(let i=0;i<170;i++){const value=pick();if(value)return value;await new Promise(resolve=>setTimeout(resolve,25));}
  throw Error(description+' · '+document.querySelector('#root').innerText.slice(-500));
}
function render(key){
  flushSync(()=>root.render(<ControlRuntime key={key} equipmentId={equipmentId} context={{projectId,revisionId,business:mode,
    actorUserId:actor.actorId,csrfToken:'test-csrf',visible:true}}/>));
}
try{
  for(const business of ['auxiliary','central']){
    mode=business;actor=requester;ready=false;command=undefined;mutations.length=0;render(business+'-blocked');
    (await waitFor(()=>document.querySelector('[data-target-id]'),'未显示获授权目标')).click();
    const blocked=await waitFor(()=>button('核对并申请',false),'未显示申请控件');
    check(blocked.disabled,'节点实际不可用时不应允许申请');
    ready=true;render(business+'-ready');
    (await waitFor(()=>document.querySelector('[data-target-id]:not(:disabled)'),'未读取可执行目标')).click();
    const field=await waitFor(input,'未显示数值输入');
    Object.getOwnPropertyDescriptor(HTMLInputElement.prototype,'value').set.call(field,'22.5');
    field.dispatchEvent(new Event('input',{bubbles:true}));
    const prepare=await waitFor(()=>button('核对并申请',false)&&!button('核对并申请',false).disabled&&button('核对并申请',false),'申请入口仍被阻塞');
    prepare.click();
    const confirmation=await waitFor(()=>document.querySelector('[role=dialog]'),'没有显式确认窗');
    check(confirmation.textContent.includes('直控')&&confirmation.textContent.includes('degC'),'确认窗没有明确模式和工程单位');
    check(mutations.length===0,'确认前不应写入');
    button('确认申请')?.click();
    await waitFor(()=>document.querySelector('[data-state=awaiting_approval]'),'未读取实际待审批命令');
    check(mutations.length===1&&mutations[0].body.engineeringUnit==='degC'&&mutations[0].body.parameter.value==='22.5','提交没有使用发布单位和原始数值');
    check(button('核对并审批')?.disabled,'发起者不能审批本命令');
    actor=reviewer;render(business+'-review');
    (await waitFor(()=>button('详情')&&!button('详情').disabled&&button('详情'),'审批者未看到原命令')).click();
    (await waitFor(()=>button('核对并审批')&&!button('核对并审批').disabled&&button('核对并审批'),'独立审批者未获得审批入口')).click();
    check(mutations.length===1,'打开审批确认不应写入');
    (await waitFor(()=>button('确认审批'),'缺失审批确认')).click();
    await waitFor(()=>document.querySelector('[data-state=sent]'),'协议回执应停在等待独立反馈');
    check(mutations.length===2&&mutations[1].body.commandId===mutations[0].body.commandId,'审批必须针对同一原命令');
    check(!document.querySelector('[data-state=protocol_completed]'),'不能仅凭协议回执标记独立反馈完成');
  }
  result.dataset.status='passed'; result.textContent='PASS: 辅控、集控共用中心入口、未就绪拒绝、确认、单位、独立审批及等待设备反馈';
}catch(error){result.dataset.status='failed';result.textContent=error.stack+'\n'+JSON.stringify({mutations,parameter:command?.parameter});}
