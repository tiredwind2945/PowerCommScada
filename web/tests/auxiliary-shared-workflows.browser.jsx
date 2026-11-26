// Production components with in-memory HTTP. No request reaches a product API.
import React,{useEffect,useRef,useState} from 'react';
import {createRoot} from 'react-dom/client';
import {Dialog,Field} from '../shared/ui/engineering-ui.jsx';
import {HelpTooltip} from '../shared/ui/Tooltip.jsx';
import {AuxiliaryCreation} from '../features/auxiliary/engineering/AuxiliaryCreation.jsx';
import {ProjectSetup} from '../workspaces/engineering/ProjectSetup.jsx';
import {newSource} from '../features/project/setup-client.mjs';
import {AuxiliaryRuntime as EngineeringRuntime} from '../features/auxiliary/engineering/AuxiliaryRuntime.jsx';
import {AuxiliaryBusinessFrame} from '../features/auxiliary/v2/AuxiliaryBusinessFrame.jsx';
import {mountAuxiliarySurface} from '../features/auxiliary/v2/runtime.mjs';
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
import {AlarmRuntime} from '../features/alarms/AlarmRuntime.jsx';
import {AlarmEditor} from '../features/alarms/AlarmEditor.jsx';
import {createRule} from '../features/alarms/model.mjs';
import {createEquipment,createStation} from '../features/equipment/model.mjs';
import styles from '../features/auxiliary/v2/live-surface.css?url';
import '../workspaces/engineering/engineering.css';
import '../workspaces/engineering/project-setup.css';
import '../hosts/scada/scada.css';
import '../app/app-shell.css';
import '../app/management-theme.css';
import '../app/central-theme.css';
import '../app/central-unified.css';

const query=new URLSearchParams(location.search),mode=query.get('mode')||'creation',preview=query.has('preview'),business=query.get('business')||'auxiliary';
const source={...newSource(),channelId:'c',name:'照明装置',protocolId:'iec104',nodeId:'n',remoteAddress:'192.0.2.1',port:2404,commonAddress:1,stationTimeZone:'Asia/Shanghai',files:[{fileId:'f',name:'照明.csv',format:'csv',size:25,sha256:'a'.repeat(64),sheetName:'',headerRow:1,mapping:{},defaults:{}}]};
const mapping={equipmentId:'e',slotId:'state',pointId:'point-1',inputBindingId:'input-1',equipmentBindingId:'binding-1',channelId:'c',fileId:'f',sourceKey:'source-1',sourceSheet:'遥信',sourceRow:2,ioa:101,typeId:30,unit:''};
const initial={schemaVersion:'1',projectId:'p',projectRowVersion:'1',revisionId:'r',projectName:'辅控隔离工程',revisionRowVersion:'1',setupRowVersion:'1',nodeIds:['n'],channelCount:1,pointCount:1,screenCount:0,generationInputCurrent:false,setup:{schemaVersion:1,projectId:'p',scheme:'auxiliary',sources:[source],drawings:[],resolutions:{},auxiliaryDraft:{schemaVersion:1,identitySeed:'seed',stationName:'本站',acquisitionMode:'collect',forwardingTargets:[],runtime:{schemaVersion:1,purpose:'field',confirmed:true,mappings:[mapping]}}}};
const directory={schemaVersion:1,projectId:'p',stations:[{...createStation(),stationId:'s',name:'本站',code:'S'}],areas:[],equipment:[{...createEquipment('s'),equipmentId:'e',name:'照明回路1',category:'lighting',code:'L1',configurationStatus:'ready',slots:[{slotId:'state',name:'开关状态',allowedPointTypes:['single_point'],unit:'',required:true}],pointBindings:[{bindingId:'binding-1',slotId:'state',pointId:'point-1'}]}]};
const records=Array.from({length:query.has('large')?51:3},(_,i)=>({rule:{...createRule('p','r'),ruleId:`rule-${i+1}`,pointId:'point-1',nodeId:'n',channelId:'c',bindingId:'b'},state:{rowVersion:'2',active:true,acknowledged:false,synchronized:true,indeterminate:false,occurrenceId:`occ-${i+1}`}}));
let saved=JSON.parse(sessionStorage.getItem('fixture.setup')||'null')||structuredClone(initial);
let receipt=JSON.parse(sessionStorage.getItem('fixture.receipt')||'null');
const calls=JSON.parse(sessionStorage.getItem('fixture.calls')||'[]');
window.fixture={records,calls,loseNext:false,receiptAvailable:!receipt,readable:true,ready:true,denied:false,ackFailure:false,opened:0,commits:0};
const json=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}});
const originalFetch=window.fetch;
window.fetch=async(url,options={})=>{
 const u=new URL(url,location.href);if(!u.pathname.startsWith('/api/'))return originalFetch(url,options);
 const body=options.body?JSON.parse(options.body):{},method=options.method||'GET',entry={path:u.pathname,method,body};
 calls.push(entry);sessionStorage.setItem('fixture.calls',JSON.stringify(calls));
 if(u.pathname==='/api/v1/engineering/operation')return window.fixture.receiptAvailable?json(receipt):json({message:'原回执暂不可读'},403);
 if(u.pathname==='/api/v1/engineering/setup'&&method==='GET')return window.fixture.readable?json(saved):json({message:'当前草稿暂不可读'},403);
 if(['/api/v1/engineering/setup','/api/v1/engineering/initialize','/api/v1/engineering/generate'].includes(u.pathname)&&method==='POST'){
  const action=u.pathname.split('/').at(-1)==='setup'?'save':u.pathname.split('/').at(-1);
  saved={...saved,revisionId:body.revisionId,revisionRowVersion:String(Number(saved.revisionRowVersion)+1),setupRowVersion:String(Number(saved.setupRowVersion)+1),setup:body.setup||saved.setup,generationInputCurrent:action==='generate'};
  receipt={schemaVersion:'1',projectId:'p',revisionId:saved.revisionId,operationId:body.operationId,action,revisionRowVersion:saved.revisionRowVersion,setupRowVersion:saved.setupRowVersion};
  sessionStorage.setItem('fixture.setup',JSON.stringify(saved));sessionStorage.setItem('fixture.receipt',JSON.stringify(receipt));
  if(window.fixture.loseNext){window.fixture.loseNext=false;window.fixture.receiptAvailable=false;return json({message:'隔离模拟响应丢失'},503);}
  window.fixture.receiptAvailable=true;return json(receipt);
 }
 if(u.pathname==='/api/v1/engineering/plan')return json({...saved,ready:window.fixture.ready,issues:[],issueCount:0,files:[],candidates:[],channels:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64),auxiliaryAnalysis:{records:[{name:'照明开关状态',disposition:'input_slot',equipmentId:'e',slotId:'state',channelId:'c',fileId:'f',recordId:'source-1',sheet:'遥信',row:2,cells:['照明开关状态','101','30']}]}});
 if(u.pathname==='/api/v1/equipment/draft')return json({schemaVersion:1,projectId:'p',revisionId:'r',revisionRowVersion:saved.revisionRowVersion,rowVersion:'1',directory});
 if(u.pathname==='/api/v1/auxiliary/locations/draft')return json({schemaVersion:1,projectId:'p',revisionId:'r',revisionRowVersion:saved.revisionRowVersion,screens:[]});
 if(u.pathname==='/api/v1/alarms/draft')return json({schemaVersion:1,projectId:'p',revisionId:'r',revisionRowVersion:'1',rules:[]});
 if(u.pathname==='/api/v1/alarms/states'){if(window.fixture.pauseStates)await new Promise(resolve=>{window.fixture.resumeStates=resolve;});return window.fixture.denied?json({message:'当前无告警权限'},403):json({schemaVersion:1,projectId:'p',configRevision:'r',states:records});}
 if(u.pathname==='/api/v1/alarms/ack'){
  if(window.fixture.ackFailure)return json({message:'确认结果未知'},503);
  const record=records.find(item=>item.rule.ruleId===body.ruleId);record.state={...record.state,acknowledged:true,acknowledgementId:body.acknowledgementId,rowVersion:'3'};return json({schemaVersion:1,projectId:'p',configRevision:'r',record});
 }
 return json({message:'此隔离夹具未开放该能力'},403);
};
const context={projectId:'p',revisionId:'r',project:{projectId:'p',name:initial.projectName,rowVersion:'1',status:'pending_activation'},actorUserId:'operator-1',epoch:1,csrfToken:'isolated-csrf',business,visible:true,editable:true,onSessionExpired:()=>{window.fixture.expired=true;}};
function Monitoring({onOpenAlarms}){
 const root=useRef(null);
 useEffect(()=>{
  const shadow=root.current.attachShadow({mode:'open'}),link=document.createElement('link'),host=document.createElement('section');
  host.className='aux-app aux-native';link.rel='stylesheet';link.href=styles;shadow.append(link,host);let page;
  link.onload=()=>{page=mountAuxiliarySurface(host,{embeddedShell:true,asset:name=>new URL('../features/auxiliary/assets/'+name,import.meta.url).href,snapshot:projectAuxiliarySnapshot({directory,revisionId:'r',points:[],readings:{},alarms:records,preview}),onOpenAlarms,onOpenOpsView:view=>{if(view==='alarms')onOpenAlarms();}});window.fixture.surface=page;};
  return()=>page?.destroy();
 },[]);
 return <section ref={root} className="aux-prototype-host"/>;
}
function TooltipDialogFixture(){
 const [open,setOpen]=useState(false);
 return <section className="pc-task-page"><button className="pc-control" onClick={()=>setOpen(true)}>打开校验弹窗</button>{open&&<Dialog title="字段核验" titleAside={<HelpTooltip label="弹窗参数说明" content="弹窗内提示同样支持键盘和触屏，关闭提示不改变字段。"/>} onClose={()=>setOpen(false)}><Field standard label="校验字段" hint="这是字段的参数说明。" error="字段不能为空"><input defaultValue=""/></Field></Dialog>}</section>;
}
function App(){
 const [state,setState]=useState(saved),[view,setView]=useState('screen');
 const committed=()=>{window.fixture.commits++;};
 if(mode==='tooltip')return <TooltipDialogFixture/>;
 if(mode==='parent')return <ProjectSetup context={{...context,singlePage:true,auxiliarySetup:true,onCommitted:committed,onCloseAuxiliary:()=>{}}}/>;
 if(mode==='creation')return <AuxiliaryCreation context={{...context,onCommitted:committed}} initialState={state} onPreview={()=>{}} onBack={()=>{}}/>;
 if(mode==='alarm-editor')return <AlarmEditor context={context}/>;
 if(mode==='alarms')return <AlarmRuntime context={context}/>;
 if(mode==='mapping')return <main><EngineeringRuntime context={context} state={state} onSaved={value=>{setState(value);committed();}} onPendingChange={value=>{window.fixture.pending=value;}}/></main>;
 return <AuxiliaryBusinessFrame path="/ops" context={{workspaces:[{entryPath:'/ops'}]}} state={{opsView:view}} session={{}} onAction={()=>{}}>{view==='screen'?<Monitoring onOpenAlarms={()=>{window.fixture.opened++;setView('alarms');}}/>:<main id="ops-panel"><button type="button" className="pc-control pc-control--compact" onClick={()=>setView('screen')}>返回监控</button><AlarmRuntime context={context}/></main>}</AuxiliaryBusinessFrame>;
}
createRoot(document.getElementById('root')).render(<section className={query.has('standalone')?undefined:'pc-app-shell'} data-business={business}><div className="pc-workspace-main"><div className="scada-workspace"><div className={['monitor','alarms'].includes(mode)?undefined:'pc-single-engineering'} id={mode==='monitor'?undefined:mode==='alarms'?'ops-panel':'engineering-panel'}><App/></div></div></div></section>);
