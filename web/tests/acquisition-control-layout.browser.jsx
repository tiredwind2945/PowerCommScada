import React,{useRef,useState} from 'react';
import {createRoot} from 'react-dom/client';
import {ScadaPoints} from '../features/points/ScadaPoints.jsx';
import {AcquisitionHeader} from '../workspaces/engineering/AcquisitionHeader.jsx';
import {IconButton} from '../shared/ui/Tooltip.jsx';
import {ArrowClockwise} from '@phosphor-icons/react';
import '../workspaces/engineering/project-setup.css';
import '../workspaces/engineering/acquisition-channels.css';
import '../workspaces/engineering/engineering.css';
import '../shared/ui/controls.css';
import '../app/app-shell.css';
import '../app/technology-blue-theme.css';
import '../shared/ui/scrollbars.css';

const sha='a'.repeat(64),channel={id:'c1',name:'模拟设备',protocol:'iec104',commonAddress:1,enabled:true};
const projectId='fixture-project',revisionId='fixture-draft',base={projectId,revisionId,revisionRowVersion:'3'};
const names={remote:'模拟断路器',analog:'电压设定',feedback:'电压反馈'};
const remote={targetId:'t1',equipmentId:'fixture-1',pointId:'remote',pointName:names.remote,action:'close',
  channelId:'c1',ca:1,ioa:71,editable:true};
const setpoint={...remote,targetId:'t2',pointId:'analog',pointName:names.analog,action:'setpoint',ioa:72,unit:'kV',
  minimum:'16',maximum:'30',step:'0.5',feedbackPointId:'feedback',feedbackPointName:names.feedback,tolerance:'0.1'};
const acquisition={schemaVersion:1,available:true,stale:false,editable:true,acquisitionGeneration:'3',acquisitionSha256:sha,
  catalogSha256:'b'.repeat(64),targets:[remote,setpoint]};
const controlPoints=[remote,setpoint].map(row=>({
  targetId:row.targetId,pointId:row.pointId,nodeId:'node',equipmentId:'fixture-1',action:row.action,
  configRevision:'forwarding-config-only',enabled:false,approvalRequired:true,executionMode:'protocol',
  protocolControl:{channelId:'c1',commonAddress:1,ioa:row.ioa,selectBeforeExecute:true,typeId:row.action==='setpoint'?50:45},
  ...(row.action==='setpoint'?{minimum:row.minimum,maximum:row.maximum,operation:{unit:row.unit},feedback:{pointId:'feedback'}}:{})
}));
const requests=[],modeWrites=[];let failNextRead=false,version=3, channelEnabled=true;
const originalConfig={schemaVersion:2,projectId,destinations:[],mappings:[],iec104Ranges:[],controlPoints};
let draft=originalConfig;
globalThis.fetch=async(input,options={})=>{
  const url=new URL(input,'https://fixture.invalid'),path=url.pathname;
  requests.push([path,options.method||'GET']);
  if(failNextRead&&['/api/forward-local/v1/control-targets','/api/v1/forwarding/draft'].includes(path)){
    failNextRead=false;
    return Response.json({code:'READ_FAILED'},{status:503});
  }
  const scoped={...base,revisionRowVersion:String(version)};
  switch(path){
    case '/api/forward-local/v1/directory':return Response.json({schemaVersion:1,ok:true,generation:'3',sha256:sha,
      configuration:{schemaVersion:1,channels:[channel],points:[],destinations:[],mappings:[]}});
    case '/api/forward-local/v1/control-targets':return Response.json(acquisition);
    case '/api/v1/forwarding/draft':{
      if(options.method==='PUT'){
        const body=JSON.parse(options.body);
        if(body.expectedRevisionRowVersion!==String(version)||body.expectedConfigurationRowVersion!==String(version-2))
          return Response.json({code:'STALE'},{status:409});
        modeWrites.push(body);draft=body.configuration;version++;
        return Response.json({schemaVersion:1,...base,revisionRowVersion:String(version),configurationRowVersion:String(version-2),
          operationId:body.operationId,contentSha256:sha,replayed:false});
      }
      return Response.json({schemaVersion:1,...scoped,configurationRowVersion:String(version-2),contentSha256:sha,configuration:draft});
    }
    case '/api/v1/forwarding/published':return Response.json({schemaVersion:1,...scoped,configurationRowVersion:String(version-2),contentSha256:sha,configuration:draft});
    case '/api/v1/draft-channels/list':return Response.json({schemaVersion:'1',...scoped,nextAfterChannelId:null,
      channels:[{channelId:'c1',nodeId:'node',rowVersion:'1',enabled:channelEnabled,role:'acquisition',protocolId:'iec104',iec104Client:{commonAddress:1}}]});
    case '/api/v1/equipment/draft':return Response.json({schemaVersion:1,...scoped,rowVersion:'1',directory:{
      schemaVersion:1,projectId,stations:[{stationId:'station',name:'模拟站',code:'',description:''}],areas:[],
      equipment:[{equipmentId:'fixture-1',stationId:'station',areaId:'',name:channel.name,category:'general',code:'',description:'',
        configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots:[],pointBindings:[]}]}});
    case '/api/v1/forwarding/sources/page':{
      const request=JSON.parse(options.body),ids=request.selectedPointIds;
      const points=[...ids].sort().map(pointId=>({pointId,name:names[pointId],type:pointId==='remote'?'single_point':'analog',
        unit:pointId==='remote'?'':'kV',sourceStatus:'active',sources:[{bindingId:pointId+'-bind',channelId:'c1',nodeId:'node',
          ioa:1,typeId:pointId==='remote'?1:13,enabled:true}],selectionIndex:ids.indexOf(pointId)}));
      return Response.json({schemaVersion:1,...scoped,nodes:[{nodeId:'node'}],points,channels:[],
        nextAfterPointId:'',totalCount:points.length,totalPages:1,pageSize:request.pageSize,pageNumber:1});
    }
    default:throw Error('Unexpected fixture request '+path);
  }
};
function Fixture({business,initial,editable=true,published=false}){
  const [kind,setKind]=useState(initial),[refreshVersion,setRefreshVersion]=useState(0),[headerEditing,setHeaderEditing]=useState(false);
  const stage=useRef({operations:[],catalog:null,onChange(){}});
  return <><AcquisitionHeader page="points" pointActions={<>
    <IconButton label="刷新" help="刷新点表" icon={<ArrowClockwise size={18}/>} onClick={()=>setRefreshVersion(v=>v+1)}/>
    {headerEditing?<><button className="eg-button" onClick={()=>setHeaderEditing(false)}>取消修改</button><button className="ps-primary">保存并生效</button></>:
      <><span className="ps-tag">已发布 · 只读</span><button className="eg-button primary" onClick={()=>setHeaderEditing(true)}>开始编辑</button></>}
  </>}/><ScadaPoints context={{refreshVersion,projectId,revisionId,actorUserId:'tester',csrfToken:'fixture',epoch:1,editable,published,visible:true,
    business,localForward:business==='forward',controlPointStage:business==='forward'?stage:undefined}}
    selectedPointKind={kind} onPointKindChange={setKind} embedded drawer fixedChannelId="c1"/></>;
}
const root=createRoot(document.querySelector('#app')),result=document.querySelector('#result');
const check=(condition,message)=>{if(!condition)throw Error(message);};
const pause=()=>new Promise(done=>setTimeout(done,25));
async function until(pick,message){
  for(let i=0;i<180;i++){const v=pick();if(v)return v;await pause();}
  throw Error(message+': '+document.querySelector('#app').innerText);
}
const button=label=>[...document.querySelectorAll('button')].find(el=>(el.textContent.trim()||el.getAttribute('aria-label'))===label);
const classes=['eg-device-points eg-config-data','eg-list-pane ps-point-list','eg-pane-heading','eg-toolbar eg-point-toolbar eg-data-toolbar',
  'eg-table-wrap ps-point-table-wrap','eg-data-table ps-point-table'];
function signature(){
  const selectors=['.eg-device-points','.eg-list-pane','.eg-pane-heading','.eg-point-toolbar','.ps-point-table-wrap','.ps-point-table'];
  return selectors.map(selector=>document.querySelector(selector)?.className).join('|');
}
try{
  const headings=new Map();
  for(const business of ['forward','auxiliary','central']){
    document.body.dataset.business=business;version=3;draft=originalConfig;
    const cutoff=requests.length;
    root.render(<Fixture key={business} business={business} initial="control"/>);
    await until(()=>document.querySelector('tbody')?.textContent.includes(names.remote),'Control row did not load');
    const controlsAligned=()=>{
      const boxes=[...document.querySelectorAll('.ps-point-header-actions :is(button,.ps-tag)')].map(el=>el.getBoundingClientRect());
      return boxes.length===3&&boxes.every(box=>box.height===34&&Math.abs(box.top-boxes[0].top)<1);
    };
    check(controlsAligned(),'Refresh/status/edit alignment differs for '+business);
    button('开始编辑').click();await until(()=>button('保存并生效'),'Missing editing controls');
    check(controlsAligned(),'Refresh/cancel/save alignment differs for '+business);
    button('取消修改').click();

    for(const [label,name] of [['遥控',names.remote],['遥调',names.analog]]){
      const tab=await until(()=>button(label),'Tab is missing');tab.click();
      await until(()=>document.querySelector('tbody')?.textContent.includes(name),'Row did not load for '+business+' / '+label);
      check(document.querySelectorAll('.eg-list-pane').length===1,'Duplicate shell for '+business);
      check(signature()===classes.join('|'),'Layout drift for '+business+': '+signature());
      const panel=document.querySelector('.ps-point-table-wrap[role="tabpanel"]');
      check(panel&&document.getElementById(panel.getAttribute('aria-labelledby'))?.textContent.trim()===label,'Tab/panel relationship was lost');
      check(document.querySelector('.eg-pane-heading .eg-point-toolbar')&&button('粘贴新增'),'Shared toolbar missing');
      await until(()=>button('设置方式')&&!button('设置方式').disabled,'Eligible channel missing execution mode settings');
      check(!document.querySelector('tbody select'),'No selector belongs in a row');
      check(!document.querySelector('.eg-pane-heading [aria-label="重新读取点表"]')&&!button('重试'),'Duplicate refresh or retry in healthy state');
      check(document.querySelector('tbody').textContent.includes('预置后执行'),'Missing effective mode');
      const actual=[...panel.querySelectorAll('thead th')].map(th=>th.textContent.trim()).join('|');
      if(!headings.has(label))headings.set(label,actual);
      else check(headings.get(label)===actual,'Column structure diverged for '+business);
    }
    failNextRead=true;button('刷新').click();
    const retry=await until(()=>button('重试'),'Failed refresh did not expose retry');
    retry.click();
    await until(()=>document.querySelector('tbody')?.textContent.includes(names.analog)&&!button('重试'),'Point refresh did not recover');
    await until(()=>button('设置方式')&&!button('设置方式').disabled,'Mode editor unavailable after refresh');
    button('设置方式').click();
    const dialog=await until(()=>document.querySelector('[role="dialog"],dialog[open]'),'Mode dialog did not open');
    check(signature()===classes.join('|'),'Mode dialog reshaped the background table');
    if(business==='forward'){
      [...dialog.querySelectorAll('button')].find(el=>el.textContent.trim()==='取消').click();
      await until(()=>!document.querySelector('[role="dialog"],dialog[open]'),'Mode dialog did not close');
    }else{
      const select=await until(()=>{const el=dialog.querySelector('select');return el&&!el.disabled&&el;},'Managed mode channel not verified');
      Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype,'value').set.call(select,'direct');
      select.dispatchEvent(new Event('change',{bubbles:true}));
      await until(()=>[names.remote,names.analog].every(name=>dialog.textContent.includes(name)),'Missing affected names in both point kinds');
      check(dialog.textContent.includes('只保存采集侧工程配置')&&dialog.textContent.includes('不投运'),'Managed mode shown as live');
      const writesBefore=modeWrites.length;
      const submit=button('保存配置草稿');
      check(submit?.disabled,'Managed change can bypass confirmation');
      dialog.querySelector('input[type=checkbox]').click();await until(()=>!submit.disabled,'Confirmation did not unlock save');
      check(modeWrites.length===writesBefore,'Preview unexpectedly wrote config');
      submit.click();
      await until(()=>document.querySelector('tbody')?.textContent.includes('直接执行')&&!document.querySelector('dialog[open]'),'Managed target mode not read back');
      check(modeWrites.length===writesBefore+1,'Managed mode must be saved atomically');
      const {configuration:stored}=modeWrites.at(-1);
      check(stored.acquisitionControlModes?.c1==='direct'&&stored.controlPoints.length===2&&stored.controlPoints.every(
        row=>row.protocolControl.selectBeforeExecute===false&&!row.enabled&&row.approvalRequired),'Managed mode draft changed unrelated fields');
      button('遥控').click();
      await until(()=>document.querySelector('tbody')?.textContent.includes('直接执行'),'Named sibling target did not inherit mode');
    }
    check(business==='forward'?requests.slice(cutoff).every(([path])=>path.startsWith('/api/forward-local/')):
      requests.slice(cutoff).every(([path])=>!path.startsWith('/api/forward-local/')),'Cross-business request');
  }
  check(requests.every(([path,method])=>method==='GET'||path==='/api/v1/forwarding/sources/page'||
    path==='/api/v1/forwarding/draft'&&method==='PUT'),'Fixture wrote outside managed draft');
  for(const [key,props] of [['role-read-only',{editable:false}],['published',{published:true}],['wrong-channel',{editable:true}]]){
    channelEnabled=key!=='wrong-channel';
    root.render(<Fixture key={key} business="central" initial="control" {...props}/>);
    await until(()=>document.querySelector('tbody')?.textContent.includes('直接执行'),'Read-only row did not render');
    await pause();
    check(!button('设置方式'),'Managed mode settings escaped capability gate: '+key);
  }
  result.dataset.status='passed';result.textContent='PASS: ScadaPoints shares one acquisition control/setpoint layout across forward, auxiliary, and central';
}catch(error){result.dataset.status='failed';result.textContent='FAIL: '+error.message;}
