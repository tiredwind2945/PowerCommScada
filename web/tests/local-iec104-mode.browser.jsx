import React,{useRef,useState} from 'react';
import {createRoot} from 'react-dom/client';
import {LocalAcquisitionControlPoints} from '../features/points/LocalAcquisitionControlPoints.jsx';
import {applyLocalControlPointStage} from '../features/points/local-control-point-stage.mjs';
import {LocalControlRoutePanel} from '../features/forwarding/LocalControlRoutePanel.jsx';
import '../workspaces/engineering/engineering.css';
import '../shared/ui/controls.css';
import '../app/app-shell.css';
import '../app/technology-blue-theme.css';
import '../shared/ui/scrollbars.css';

const sha='a'.repeat(64), pointNames=new Map([['p1','测试遥控'],['p2','测试遥调'],['p3','另一通道']]);
const channel={id:'c1',name:'测试设备',protocol:'iec104',commonAddress:1,enabled:true};
const target={targetId:'t1',equipmentId:'fixture-1',pointId:'p1',pointName:pointNames.get('p1'),action:'close',
  channelId:'c1',ca:1,ioa:71,editable:true,revision:'r1',sourceGeneration:'3',unit:''};
const setpoint={...target,targetId:'t2',pointId:'p2',pointName:pointNames.get('p2'),action:'setpoint',ioa:72,unit:'kV',
  minimum:'16',maximum:'30',step:'0.5',feedbackPointId:'readback',tolerance:'0.1'};
const unrelated={...target,targetId:'t3',channelId:'c2',ca:2,pointId:'p3',pointName:pointNames.get('p3')};
const mkRoute=t=>({ca:t.ca,ioa:t.ioa,project:'local-project',revision:'r1',sourceGeneration:'3',peer:'fixture-master',
  point:t.pointId,target:t.targetId,action:t.action,unit:t.unit,enabled:true});
const apiCalls=[];
let acquisition={schemaVersion:1,available:true,stale:false,editable:true,acquisitionGeneration:'3',acquisitionSha256:sha,
  catalogSha256:'b'.repeat(64),targets:[target,setpoint,unrelated]};
let routing={schemaVersion:1,available:true,active:false,project:'local-project',targetRevision:'r1',generation:'2',
  draftSha256:'',published:[target,setpoint,unrelated].map(mkRoute),draft:null,targets:[target,setpoint,unrelated],
  permissions:{edit:true,publish:true,export:false,import:false,rollback:false}};
globalThis.fetch=async(input,options={})=>{
  switch(new URL(input,'https://fixture.invalid').pathname){
    case '/api/forward-local/v1/directory':return Response.json({schemaVersion:1,ok:true,generation:'3',sha256:sha,
      configuration:{schemaVersion:1,channels:[channel],points:[],destinations:[],mappings:[]}});
    case '/api/forward-local/v1/control-targets':return Response.json(acquisition);
    case '/api/forward-local/v1/control-targets/apply':{
      const body=JSON.parse(options.body);apiCalls.push({path:'targets/apply',body});
      if(body.acquisitionSha256!==sha||body.expectedCatalogSha256!==acquisition.catalogSha256)return Response.json({}, {status:409});
      const {channelId,mode}=body.operations[0].channelMode;
      acquisition={...acquisition,catalogSha256:'c'.repeat(64),channelModes:{[channelId]:mode},
        targets:acquisition.targets.map(row=>row.channelId===channelId?{...row,downstreamMode:mode}:row)};
      return Response.json(acquisition);
    }
    case '/api/forward-local/v1/control-routes':return Response.json(routing);
    case '/api/forward-local/v1/control-routes/draft':{
      const body=JSON.parse(options.body);apiCalls.push({path:'routes/draft',body});
      routing={...routing,draftSha256:'d'.repeat(64),draft:body.routes,draftModes:body.channelModes};
      return Response.json(routing);
    }
    case '/api/forward-local/v1/control-routes/publish':{
      const body=JSON.parse(options.body);apiCalls.push({path:'routes/publish',body});
      if(body.draftSha256!==routing.draftSha256||body.activationPolicy!=='local104OnActivation')return Response.json({}, {status:409});
      routing={...routing,active:false,generation:'3',published:routing.draft,publishedModes:routing.draftModes,
        draft:null,draftModes:undefined,draftSha256:'',runtimeApplyState:'notApplied',runtimeApplyReason:'notRunning'};
      return Response.json(routing);
    }
    default:throw Error('Unexpected request '+input);
  }
};
const contextBase={localForward:true,visible:true,editable:true,projectId:'local-project',actorUserId:'fixture',csrfToken:'fixture',epoch:1};
function Fixture(){
  const [kind,setKind]=useState('remote'),[readEpoch,setReadEpoch]=useState(1),[,changed]=useState(0);
  const stage=useRef({operations:[],catalog:null,onChange:()=>changed(value=>value+1)});
  const context={...contextBase,controlPointStage:stage,epoch:readEpoch};
  return <>
    <nav><button onClick={()=>setKind('remote')}>测试遥控页签</button><button onClick={()=>setKind('setpoint')}>测试遥调页签</button></nav>
    <div id="acquisition-mode"><LocalAcquisitionControlPoints context={context} channelId="c1" kind={kind}/>
      <button disabled={!stage.current.operations.length} onClick={async()=>{
        await applyLocalControlPointStage(context.csrfToken,stage.current);
        stage.current.operations=[];stage.current.catalog=null;setReadEpoch(value=>value+1);
      }}>保存采集测试配置</button>
    </div>
    <div id="forward-mode"><LocalControlRoutePanel context={contextBase} kind={kind} commonAddress={1}
      scopeEditable pointNames={pointNames}/></div>
  </>;
}
document.body.dataset.business='forward';
createRoot(document.querySelector('#app')).render(<Fixture/>);
const result=document.querySelector('#result');
const pause=()=>new Promise(done=>setTimeout(done,25));
async function until(check,error){
  for(let i=0;i<160;i++){const value=check();if(value)return value;await pause();}
  throw Error(error);
}
function verify(expect,error){if(!expect)throw Error(error);}
function assertFits(node){verify(node.scrollWidth<=node.clientWidth+1,'Dialog has a horizontal scrollbar');}
const button=(label,scope=document)=>[...scope.querySelectorAll('button')].find(b=>b.textContent.trim()===label);
const dialog=()=>[...document.querySelectorAll('[role=dialog],dialog')].find(node=>node.querySelector('button'));
async function click(label,root=()=>document){
  const b=await until(()=>{const scope=root(),el=scope&&button(label,scope);return el&&!el.disabled&&el;},'Button unavailable: '+label);
  b.click();await pause();
}
function select(element,value){
  Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype,'value').set.call(element,value);
  element.dispatchEvent(new Event('change',{bubbles:true}));
}
const bodyAt=(section)=>document.querySelector(section+' tbody')?.textContent||'';
try{
  await until(()=>bodyAt('#acquisition-mode').includes('预置后执行')&&bodyAt('#forward-mode').includes('预置后执行'),'Legacy baseline failed');
  verify(document.querySelectorAll('tbody select').length===0,'Point rows contain selectors');
  await click('设置方式',()=>document.querySelector('#acquisition-mode'));
  select(dialog().querySelector('select'),'direct');
  await until(()=>['测试遥控','测试遥调'].every(name=>dialog()?.textContent.includes(name)),'Acquisition impact list incomplete');
  assertFits(dialog());
  verify(!dialog().textContent.includes('另一通道'),'Acquisition preview escaped channel');
  verify(button('应用到编辑',dialog()).disabled,'Acquisition impact review was skipped');
  verify(apiCalls.length===0,'Acquisition preview wrote configuration');
  dialog().querySelector('input[type=checkbox]').click();
  await click('应用到编辑',dialog);
  verify(apiCalls.length===0,'Staging wrote configuration');
  await click('保存采集测试配置');
  await until(()=>bodyAt('#acquisition-mode').includes('直接执行'),'Acquisition saved mode missing');
  await click('测试遥调页签');
  await until(()=>bodyAt('#acquisition-mode').includes('测试遥调')&&bodyAt('#acquisition-mode').includes('直接执行'),'Acquisition setpoint did not inherit');
  verify(bodyAt('#forward-mode').includes('预置后执行'),'Downstream setting altered upstream');
  await click('设置方式',()=>document.querySelector('#forward-mode'));
  const upstream=dialog().querySelector('[aria-label="主站下令方式"]');
  select(upstream,'direct');
  await until(()=>['测试遥控','测试遥调'].every(name=>dialog()?.textContent.includes(name)),'Forwarding setting preview incomplete');
  assertFits(dialog());
  verify(apiCalls.length===1,'Forwarding setting preview wrote configuration');
  await click('应用到编辑',dialog);
  await click('保存并生效',()=>document.querySelector('#forward-mode'));
  await until(()=>['测试遥控','测试遥调'].every(name=>dialog()?.textContent.includes(name)),'Forwarding impact list incomplete');
  assertFits(dialog());
  verify(dialog().textContent.includes('直接执行'),'Publish review hides the new mode');
  verify(!dialog().textContent.includes('另一通道'),'Forward preview escaped channel');
  verify(apiCalls.length===1,'Forwarding preview wrote configuration');
  await click('保存并生效',dialog);
  await until(()=>document.querySelector('#forward-mode').textContent.includes('运行中尚未生效'),'Forward did not report unapplied runtime');
  const submitted=apiCalls[1]?.body;
  verify(apiCalls.map(call=>call.path).join()==='targets/apply,routes/draft,routes/publish','Unexpected writes');
  verify(submitted?.channelModes?.['1']==='direct'&&submitted.routes.filter(row=>row.ca===1).every(row=>row.upstreamMode==='direct')
    &&!submitted.routes.find(row=>row.ca===2).upstreamMode,'Forwarding channel mode not consistently saved');
  verify(!document.querySelector('tbody select'),'Point rows contain selectors after save');
  result.dataset.status='passed';result.textContent='PASS: channel-level IEC 104 modes, named impact lists, independent save and point readback';
}catch(error){result.dataset.status='failed';result.textContent='FAIL: '+error.message;}
