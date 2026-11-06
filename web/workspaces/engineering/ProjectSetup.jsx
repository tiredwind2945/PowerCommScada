import {EngineeringInspection} from './EngineeringInspection.jsx';
import {runtimeFocus} from '../../features/forwarding/runtime-focus.mjs';
import React, {useEffect,useMemo,useRef,useState} from 'react';
import {canReviewSavedForwardSetup} from '../../features/project/publication-presentation.mjs';
import {createPortal} from 'react-dom';
import {DesktopTower, FileText, HardDrives, PencilSimple} from '@phosphor-icons/react';
import {createSetupClient,emptySetup,newSource,readSetupFile,setupInputLimits,validateSetupFiles} from './../../features/project/setup-client.mjs';
import {createScreenClient} from '../../features/screens/client.mjs';
import {SceneSvg} from '../../features/screens/SceneSvg.jsx';
import {AuxiliaryPreview} from '../../features/auxiliary/AuxiliaryPreview.jsx';
import {CadEngineeringPanel} from './../../features/screens/engineering/CadEngineeringPanel.jsx';
import {convertDwgFile} from '../../features/screens/cad-conversion-client.mjs';
import {AuxiliaryCreation} from './../../features/auxiliary/engineering/AuxiliaryCreation.jsx';
import {AuxiliaryRuntime} from './../../features/auxiliary/engineering/AuxiliaryRuntime.jsx';
import {QuickForwardSetup} from './QuickForwardSetup.jsx';
import {QuickForwardBrowse} from './QuickForwardBrowse.jsx';
import {completeAddressSamples} from './quick-forward-address-review.mjs';
import {generateQuickForwarding, generateSimulationForwarding, unsupportedQuickCandidates, quickForwardingDestinations, clearQuickForwarding} from './quick-forward-generation.mjs';
import {createForwardingClient} from '../../features/forwarding/client.mjs';
import {literalIp} from '../../features/forwarding/model.mjs';
import {hostValid} from '../../shared/validation/host.mjs';
import {PublishedSummary} from './PublishedSummary.jsx';
import {SemanticReview} from './../../features/point-recognition/SemanticReview.jsx';
import {StateDefaultsPage} from './StateDefaultsPage.jsx';
import {StateDefaultsApply} from './StateDefaultsApply.jsx';
import {rememberPendingWrite,clearPendingWrite,readPendingWrite,migrateLegacyPending,withPendingWriteLock,stateMappingDigest,unknownWriteStatus} from './../../features/project/pending-write.mjs';
import './project-setup.css';
const modes=[['forward','采集转发','采集装置数据，配置上送通道与转发映射。'],['auxiliary','辅控系统','汇集消防、安防、动环等设备，配置设备与点位后使用固定业务页面。'],['central','集控系统','按站点组织多个采集来源，共用设备与画面配置。']];
const columns={sourcePointId:'源点编码',name:'测点名称',type:'点类型',ioa:'信息体地址',typeId:'ASDU 类型',unit:'单位',equipmentCode:'设备编码',equipmentName:'设备名称',category:'设备类别',propertyCode:'属性编码',stationCode:'站点编码',stationName:'站点名称',remoteAddress:'装置 IP 地址',port:'端口',commonAddress:'公共地址',nodeId:'采集节点',monitorIndex:'接收端监控索引'};
const categories=[['general','通用设备'],['fire','消防'],['security','安防'],['monitoring','在线监测'],['environment','环境 / 动环'],['power','电源'],['water','给排水'],['lighting','照明']];
const issueAdvice={
  SHEET_REQUIRED:'请在对应点表旁选择工作表，并确认表头行。',
  IOA_INVALID:'请核对 IEC104 信息体地址列或顺序编号的起始地址，并确认与实际装置一致。',
  TYPE_ID_REQUIRED:'请映射点表中的 IEC104 类型标识列；如果整张表使用同一类型，也可在确认后填写该字段的默认值。',
  POINT_TYPE_REQUIRED:'请映射点类型或 IEC104 类型标识，按装置资料确认具体语义。',
  POINT_TYPE_UNSUPPORTED:'请核对该点的类型和装置资料；暂不支持的语义不能自动转换。',
  EQUIPMENT_CODE_REQUIRED:'请映射稳定的源点编码，或填写明确的设备编码。',
  SOURCE_KEY_REQUIRED:'请映射稳定的源点编码，或同时提供设备编码和属性编码。信息体地址不能作为点位身份。',
  SOURCE_DUPLICATE:'请检查源点编码是否重复，或先补齐缺失的源点编码。',
  NODE_REQUIRED:'请在通道参数中选择已登记的采集节点；如没有可选节点，请先登记节点。',
  ROW_COLUMN_COUNT:'请核对表头行及该数据行，处理表头范围之外的内容后重新上传点表。'
};
function editable(summary){if(!summary)return null;const {generatedTemplateVersion,...data}=summary;return data;}
function newQuickSource(){return {...newSource(),port:2404,commonAddress:1};}
function newReceiverDraft(protocol='udpSender'){
  return {key:`local-${crypto.randomUUID()}`,destinationId:'',newCard:true,name:'',protocol,remoteAddress:'',remotePort:9300,stationId:0,listenAddress:'127.0.0.1',port:2404,commonAddress:1,enabled:true,mappingCount:0};
}
function receiverFromDestination(destination){
  const udp=destination.udpSender||{},iec=destination.iec104Server||{};
  return {key:destination.destinationId,destinationId:destination.destinationId,newCard:false,name:destination.name||'',protocol:destination.protocol,mappingCount:0,
    remoteAddress:udp.remoteAddress||'',remotePort:udp.remotePort??9300,stationId:udp.stationId??0,
    listenAddress:iec.listenAddress||'127.0.0.1',port:iec.port??2404,commonAddress:iec.commonAddress??1,enabled:destination.enabled!==false};
}
function blankReceiver(receiver){
  return !receiver.destinationId&&receiver.protocol==='udpSender'&&!receiver.remoteAddress.trim();
}
function clearSequentialResolutions(data){let removed=0;for(const key of Object.keys(data.resolutions||{}))if(key.startsWith('ioa.')){delete data.resolutions[key];removed++;}return removed;}
function groupPlanIssues(issues) {
  const groups=[],byKey=new Map();
  for(const issue of issues){
    // Each conflict resolution is an individual decision and must stay separate.
    const key=issue.resolutionKey?null:JSON.stringify([issue.channelId||'',issue.fileId||'',issue.code||'',issue.field||'',issue.message||'']);
    let group=key===null?null:byKey.get(key);
    if(!group){group={issue,items:[]};groups.push(group);if(key!==null)byKey.set(key,group);}
    group.items.push(issue);
  }
  return groups;
}
function InlineName({value,prefix,label,disabled,onCommit}){
  const [editing,setEditing]=useState(false),[draft,setDraft]=useState(value||'');
  useEffect(()=>{if(!editing)setDraft(value||'');},[value,editing]);
  const commit=()=>{const next=draft.trim();setEditing(false);if(next&&next!==(value||''))onCommit(next);};
  if(editing)return <span className="ps-rename-edit"><input autoFocus maxLength={128} value={draft} aria-label={`${label}名称`} onFocus={event=>event.target.select()} onChange={event=>setDraft(event.target.value)} onBlur={commit} onKeyDown={event=>{if(event.key==='Enter'){event.preventDefault();commit();}else if(event.key==='Escape'){event.preventDefault();setDraft(value||'');setEditing(false);}}}/></span>;
  return <><strong>{value?`${prefix} · ${value}`:prefix}</strong><button type="button" className="ps-rename" disabled={disabled} title="重命名" aria-label={`重命名${label}`} onClick={()=>{setDraft(value||'');setEditing(true);}}><PencilSimple size={14}/></button></>;
}
function PointTableSample({evidence}) {
  if(!evidence?.headers||!evidence?.sampleRows?.length)return null;
  const width=Math.max(evidence.headers.length,...evidence.sampleRows.map(row=>row.cells?.length||0));
  const headers=Array.from({length:Math.min(width,30)},(_,index)=>({index,name:evidence.headers.find(header=>header.index===index)?.name||'（当前表头为空）'}));
  return <div className="ps-map-table"><p>下表显示当前表头及其后的 {evidence.sampleRows.length} 行样例{width>30?'（前 30 列）':''}。如果样例中某行才是列名，请把该行的行号填入“表头行”，再重新检查；例如列名在第 2 行，就填 2。</p><table><thead><tr><th>行号</th>{headers.map(header=><th key={header.index}>{header.index+1}. {header.name}</th>)}</tr></thead><tbody>{evidence.sampleRows.map((row,index)=><tr key={`${row.row}-${index}`}><th scope="row">{row.row}</th>{headers.map(header=><td key={header.index}>{row.cells?.[header.index]??''}</td>)}</tr>)}</tbody></table></div>;
}
export function ProjectSetup({context}) {
  const business = modes.some(([id])=>id===context.business) ? context.business : '';
  const forwardOnly = business === 'forward';
  const simulation = context.patrolUdpSimulation?.projectId === context.project?.projectId ? context.patrolUdpSimulation : null;
  const [inspectionBusy,setInspectionBusy]=useState(false);
  const [loaded,setLoaded]=useState(null),[input,setInput]=useState(null),[scheme,setScheme]=useState(business),[name,setName]=useState(context.project?.name||'');
  const [busy,setBusy]=useState(false),[message,setMessage]=useState(''),[failure,setFailure]=useState(false),[dirty,setDirty]=useState(false),[uncertain,setUncertain]=useState(false);
  const [plan,setPlan]=useState(null),[details,setDetails]=useState(false),[preview,setPreview]=useState(false),[scenes,setScenes]=useState([]),[scene,setScene]=useState(null);
  const [cadOpen,setCadOpen]=useState(false),[cadPending,setCadPending]=useState(false),[runtimePending,setRuntimePending]=useState(false);
  const [placementReference,setPlacementReference]=useState(null);
  const [quickWarnings,setQuickWarnings]=useState([]),[quickForwardPending,setQuickForwardPending]=useState(false);
  const [previewEvidence,setPreviewEvidence]=useState(null);
  const [statePage,setStatePage]=useState(false),[statePageDirty,setStatePageDirty]=useState(false),[stateSaveUnknown,setStateSaveUnknown]=useState(null),[stateApplyPending,setStateApplyPending]=useState(false),[stateExternalPending,setStateExternalPending]=useState(false),[stateStorageVersion,setStateStorageVersion]=useState(0);
  const [receiverDrafts,setReceiverDrafts]=useState(()=>[newReceiverDraft(simulation?'simulation':'udpSender')]),[receiverPending,setReceiverPending]=useState(false),[forwardingUnsupported,setForwardingUnsupported]=useState(''),[forwardingUnread,setForwardingUnread]=useState(false),[forwardingReadFailed,setForwardingReadFailed]=useState(false);
  const simulationActive=!!simulation&&receiverDrafts.some(receiver=>receiver.protocol==='simulation');
  const editReceiver=(index,patch)=>{if(patch.protocol==='simulation'&&receiverDrafts.some((receiver,position)=>position!==index&&receiver.protocol==='simulation')){setFailure(true);setMessage('本机模拟只能配置一个转发目标。');return;}setReceiverDrafts(previous=>previous.map((receiver,position)=>position===index?{...receiver,...patch}:receiver));setReceiverPending(true);setPlan(null);};
  const addReceiver=()=>{if(receiverDrafts.length>=100){setFailure(true);setMessage('最多配置 100 个转发目标。');return;}setReceiverDrafts(previous=>[...previous,newReceiverDraft()]);setReceiverPending(true);setPlan(null);setFailure(false);setMessage('');};
  const removeReceiver=index=>{const receiver=receiverDrafts[index];if(!receiver)return;if(receiver.destinationId&&typeof globalThis.confirm==='function'&&!globalThis.confirm(`保存后将删除转发目标“${receiver.name||index+1}”及其映射，是否继续？`))return;setReceiverDrafts(previous=>previous.length>1?previous.filter((_,position)=>position!==index):[newReceiverDraft(simulation?'simulation':'udpSender')]);setReceiverPending(true);setPlan(null);setFailure(false);setMessage('已修改转发目标；保存草稿后生效。');};
  const resolveReceiver=()=>{setReceiverPending(false);};
  async function clearUnsupportedForwarding(){
    if(!client||!forwardOnly||busyRef.current||!loaded?.revisionId)return;
    if(typeof globalThis.confirm==='function'&&!globalThis.confirm('将删除现有全部转发目标和映射，之后可按快捷方式重新配置。是否继续？'))return;
    busyRef.current=true;setBusy(true);setQuickForwardPending(true);setFailure(false);setMessage('正在清除现有转发配置…');
    try{
      const scope={projectId:context.project.projectId,revisionId:loaded.revisionId,actorUserId:context.actorUserId,csrfToken:context.csrfToken,epoch:context.epoch,isCurrent:()=>current.current&&callbacks.current.project?.projectId===context.project.projectId&&callbacks.current.epoch===context.epoch};
      const result=await clearQuickForwarding(scope);
      if(!current.current)return;
      if(result.receipt)setLoaded(previous=>previous?{...previous,revisionRowVersion:result.receipt.revisionRowVersion,forwardingSaved:false}:previous);
      setReceiverDrafts([newReceiverDraft(simulation?'simulation':'udpSender')]);
      setForwardingUnsupported('');setForwardingUnread(false);setForwardingReadFailed(false);setReceiverPending(false);
      setMessage('已清除现有转发配置；可重新添加快捷转发目标，或直接发布只采集。');
    }catch(error){errorMessage(error);}finally{if(current.current){busyRef.current=false;setBusy(false);setQuickForwardPending(false);}}
  }
  const pendingQuickSource=useRef(null);if(!pendingQuickSource.current)pendingQuickSource.current=newQuickSource();
  const sourceRefs=useRef(new Map());
  const callbacks=useRef(context),current=useRef(true),serial=useRef(0),revision=useRef(''),snapshot=useRef(null),inputRef=useRef(null),busyRef=useRef(false);
  callbacks.current=context;snapshot.current=loaded;inputRef.current=input;
  useEffect(()=>()=>{current.current=false;serial.current++;},[]);
  const client=useMemo(()=>context.project?createSetupClient({projectId:context.project.projectId,csrfToken:context.csrfToken,isCurrent:()=>current.current&&callbacks.current.project?.projectId===context.project.projectId&&callbacks.current.epoch===context.epoch}):null,[context.project?.projectId,context.csrfToken,context.epoch]);
  useEffect(()=>{callbacks.current.onPendingChange?.(busy||inspectionBusy||dirty||uncertain||cadPending||runtimePending||quickForwardPending||receiverPending||statePageDirty||!!stateSaveUnknown||stateApplyPending||stateExternalPending);},[busy,inspectionBusy,dirty,uncertain,cadPending,runtimePending,quickForwardPending,receiverPending,statePageDirty,stateSaveUnknown,stateApplyPending,stateExternalPending]);
  useEffect(()=>{if(!receiverPending&&!statePageDirty&&!stateSaveUnknown&&!stateApplyPending&&!stateExternalPending)return;const warn=event=>{event.preventDefault();event.returnValue='';};window.addEventListener('beforeunload',warn);return()=>window.removeEventListener('beforeunload',warn);},[receiverPending,statePageDirty,stateSaveUnknown,stateApplyPending,stateExternalPending]);
  useEffect(()=>{if(!context.singlePage||!statePage)return;const advanced=document.getElementById('engineering-advanced-details');if(advanced&&(stateSaveUnknown||stateExternalPending))advanced.open=true;const siblings=['engineering-point-details','engineering-forward-details'].map(id=>document.getElementById(id)).filter(Boolean);siblings.forEach(element=>{element.inert=true;});return()=>siblings.forEach(element=>{element.inert=false;});},[context.singlePage,statePage,stateSaveUnknown,stateExternalPending]);
  async function load(id=context.revisionId){
    if(!client||!id||busyRef.current)return;
    busyRef.current=true;setBusy(true);const token=++serial.current;
    try {const result=await client.read(id);if(!current.current||token!==serial.current)return;
      if(forwardOnly){
        // Forwarding is a separate task: a missing permission must not hide the
        // acquisition draft. Complex targets stay in the detailed editor.
        try{const forwarding=await createForwardingClient({projectId:context.project.projectId,revisionId:id,csrfToken:context.csrfToken}).draft();
          if(!current.current||token!==serial.current)return;
          result.forwardingSaved=forwarding.configuration.destinations.length>0||forwarding.configuration.mappings.length>0;
          try{const destinations=quickForwardingDestinations(forwarding.configuration);
            const counts=new Map();for(const mapping of forwarding.configuration.mappings||[])counts.set(mapping.destinationId,(counts.get(mapping.destinationId)||0)+1);
            setReceiverDrafts(destinations.length?destinations.map(destination=>({...receiverFromDestination(destination),mappingCount:counts.get(destination.destinationId)||0})):[newReceiverDraft(simulation?'simulation':'udpSender')]);
            setForwardingUnsupported('');setForwardingUnread(false);setForwardingReadFailed(false);
          }catch(error){setReceiverDrafts([newReceiverDraft(simulation?'simulation':'udpSender')]);setForwardingUnsupported(error.message||'现有转发配置需要详细核对。');setForwardingUnread(true);setForwardingReadFailed(false);}
          setReceiverPending(false);
        }catch(error){if(!current.current||token!==serial.current)return;if(error.status===401)throw error;result.forwardingSaved=false;setReceiverDrafts([newReceiverDraft(simulation?'simulation':'udpSender')]);setForwardingUnsupported(error.status===403?'无权读取转发配置，本次仅核对采集配置。':'无法读取转发配置，本次仅核对采集配置。');setForwardingUnread(true);setForwardingReadFailed(true);setReceiverPending(false);}
      }
      revision.current=id;setLoaded(result);setName(result.projectName);setScheme(result.setup?.scheme||business);setInput(editable(result.setup));setPlan(null);setDirty(false);setUncertain(false);setPreview(result.generationInputCurrent??result.generationCurrent);callbacks.current.onSetupRead?.({revisionId:id,generated:result.generationInputCurrent??result.generationCurrent});setFailure(false);setMessage('');if(!forwardOnly&&(result.generationInputCurrent??result.generationCurrent))await loadScenes(id);
    }catch(error){errorMessage(error);}finally{if(current.current){busyRef.current=false;setBusy(false);}}
  }
  useEffect(()=>{if(context.revisionId&&context.revisionId!==revision.current)void load(context.revisionId);},[context.revisionId,client]);

  useEffect(()=>{if(!loaded?.setup||!context.revisionId)return;const suffix=`${context.actorUserId||''}:${context.project?.projectId}:${context.revisionId}`,pointKey=`state-defaults-unknown:${suffix}`,saveKey=`state-defaults-save:${suffix}`;
    function syncPending(){try{const point=readPendingWrite(pointKey),save=readPendingWrite(saveKey);setStateExternalPending(!!point||!!save);setStateSaveUnknown(save);if((point||save)&&!dirty&&!receiverPending&&!statePageDirty&&!context.locked&&!busy&&!uncertain)setStatePage(true);}catch{setStateSaveUnknown({corrupt:true});}}
    syncPending();let live=true;void withPendingWriteLock(`state-defaults:${context.project.projectId}:${context.revisionId}`,async()=>{await migrateLegacyPending(saveKey);await migrateLegacyPending(pointKey,async old=>old.stateSemantics?{pointId:old.pointId,oldVersion:old.oldVersion,stateDigest:await stateMappingDigest(old.stateSemantics),saved:old.saved}:old);}).then(()=>{if(live){syncPending();setStateStorageVersion(value=>value+1);}}).catch(()=>{});const listener=event=>{if(event.key===pointKey||event.key===saveKey)syncPending();};window.addEventListener('storage',listener);return()=>{live=false;window.removeEventListener('storage',listener);};
  },[loaded?.setup,context.revisionId,context.project?.projectId,context.actorUserId,dirty,receiverPending,statePageDirty,context.locked,busy,uncertain]);
  const seenExternalVersion=useRef(context.refreshVersion);
  useEffect(()=>{
    if(seenExternalVersion.current===context.refreshVersion||busy||busyRef.current||dirty||receiverPending||uncertain)return;
    seenExternalVersion.current=context.refreshVersion;
    if(revision.current)void load(revision.current);
  },[context.refreshVersion,busy,dirty,receiverPending,uncertain]);
  useEffect(()=>{
    if(context.project?.activeRevisionId&&!context.revisionId&&!busyRef.current&&!dirty&&revision.current){
      revision.current='';setLoaded(null);setInput(null);setScheme(business);setPreview(false);setPlan(null);setMessage('');
    }
  },[context.revisionId,context.project?.activeRevisionId,busy,dirty]);
  useEffect(()=>{if(!loaded&&!dirty)setName(context.project?.name||'');},[context.project?.name,loaded,dirty]);
  function errorMessage(error){if(!current.current)return;setFailure(true);setMessage(error.message||'工程操作未完成，请重新读取。');if(error.operationId)setUncertain(true);if(error.status===401)callbacks.current.onSessionExpired?.();}
  function edit(next){setInput(next);setDirty(true);setPreview(false);setFailure(false);setMessage('');}
  function sourceEdit(index,key,value){const data=structuredClone(inputRef.current||emptySetup(context.project.projectId,scheme));if(forwardOnly&&!data.sources[index]&&index===0)data.sources.push(structuredClone(pendingQuickSource.current));data.sources[index][key]=value;edit(data);}
  function fileEdit(index,fileIndex,key,value){const data=structuredClone(inputRef.current),file=data.sources[index].files[fileIndex];const changedStructure=(key==='sheetName'||key==='headerRow')&&file[key]!==value;const changed=JSON.stringify(file[key])!==JSON.stringify(value);const cleared=changed?clearSequentialResolutions(data):0;file[key]=value;if(changedStructure){file.mapping={};if(key==='sheetName')delete file.dataEndRow;setPlan(previous=>previous&&({...previous,files:previous.files.map(entry=>entry.fileId===file.fileId?{...entry,headers:[],sampleRows:[]}:entry)}));}edit(data);if(cleared)setMessage('点表设置已更改，之前的顺序地址变更确认已清除；请重新检查并核对。');else if(changedStructure)setMessage(key==='sheetName'?'工作表已更改，字段映射和结束行已清除；请复核编号及默认值后重新检查。':'表头已更改，字段映射已清除；请复核结束行、编号及默认值后重新检查。');}
  const cadReadOptions=()=>({convertDwg:file=>convertDwgFile({projectId:context.project.projectId,csrfToken:context.csrfToken,isCurrent:()=>current.current&&callbacks.current.epoch===context.epoch},file)});
  async function addFiles(files,index,drawing=false){
    if(busyRef.current)return;busyRef.current=true;setBusy(true);
    try{let data=structuredClone(inputRef.current||emptySetup(context.project.projectId,scheme));
      const uploads=[];for(const file of files){if(drawing&&/\.dwg$/i.test(file.name))setMessage('正在转换并检查 DWG 原图…');const upload=await readSetupFile(file,drawing,cadReadOptions());uploads.push(forwardOnly&&!drawing?{...upload,ioaStart:1}:upload);}
      if(!current.current)return;
      if(forwardOnly&&index!==undefined){
        const existing=data.sources[index]?.files?.length||0;
        if(existing+uploads.length>1)throw Error('一个采集装置只能使用一个点表；请为其他点表添加采集通道。');
      }
      if(drawing){if(data.drawings.length+uploads.length>8)throw Error('最多上传 8 份 CAD 文件。');data.drawings.push(...uploads);}
      else if(index===undefined){for(const f of uploads){const source=forwardOnly?newQuickSource():newSource();source.name=f.name.replace(/\.[^.]*$/,'');source.files=[f];data.sources.push(source);}}
      else {if(forwardOnly&&!data.sources[index]&&index===0)data.sources.push(structuredClone(pendingQuickSource.current));const source=data.sources[index];if(forwardOnly&&!source.files.length&&source.name==='采集通道'&&uploads.length)source.name=uploads[0].name.replace(/\.[^.]*$/,'');source.files.push(...uploads);}
      validateSetupFiles(data);
      const cleared=!drawing&&uploads.length?clearSequentialResolutions(data):0;edit(data);if(cleared)setMessage('点表已添加，之前的顺序地址变更确认已清除；请重新检查并核对。');
    }catch(error){errorMessage(error);}finally{busyRef.current=false;setBusy(false);}
  }
  async function replaceFile(file,index,j,drawing=false){
    if(!file||busyRef.current)return;busyRef.current=true;setBusy(true);
    try{if(drawing&&/\.dwg$/i.test(file.name))setMessage('正在转换并检查 DWG 原图…');const next=await readSetupFile(file,drawing,cadReadOptions());if(!current.current)return;const data=structuredClone(inputRef.current);const files=drawing?data.drawings:data.sources[index].files;const prior=files[j],sameFile=next.sha256===prior.sha256&&next.format===prior.format;const addressRule=!drawing&&forwardOnly&&(prior.ioaStart!==undefined||!sameFile)?{ioaStart:prior.ioaStart??1}:{};const rowRange=sameFile&&prior.dataEndRow!==undefined?{dataEndRow:prior.dataEndRow}:{};files[j]=sameFile||drawing?{...next,...addressRule,...rowRange,fileId:prior.fileId,mapping:prior.mapping,defaults:prior.defaults,sheetName:prior.sheetName,headerRow:prior.headerRow}:{...next,...addressRule,fileId:prior.fileId,defaults:prior.defaults};validateSetupFiles(data);const cleared=!drawing&&!sameFile?clearSequentialResolutions(data):0;edit(data);if(!drawing&&!sameFile){setPlan(null);setMessage(cleared?'点表已替换，顺序地址变更确认、工作表和字段映射已清除；请重新检查并核对。':'点表已替换，工作表和字段映射已重置；请核对编号、行顺序和默认值后重新检查。');}}
    catch(error){errorMessage(error);}finally{busyRef.current=false;setBusy(false);}
  }
  function removeSource(index){if(!inputRef.current?.sources?.[index])return;const data=structuredClone(inputRef.current);data.sources.splice(index,1);const cleared=clearSequentialResolutions(data);if(!data.sources.length)pendingQuickSource.current=newQuickSource();edit(data);if(cleared)setMessage('装置已移除，之前的顺序地址变更确认已清除；请重新检查并核对。');}
  function addSource(){const data=structuredClone(inputRef.current||emptySetup(context.project.projectId,scheme));if(!data.sources.length)data.sources.push(structuredClone(pendingQuickSource.current));const limit=setupInputLimits(scheme).sources;if(data.sources.length>=limit){setFailure(true);setMessage(`最多添加 ${limit} 个采集通道。`);return;}data.sources.push(newQuickSource());edit(data);}
  function removeFile(index,j){const data=structuredClone(inputRef.current);data.sources[index].files.splice(j,1);const cleared=clearSequentialResolutions(data);edit(data);if(cleared)setMessage('点表已移除，之前的顺序地址变更确认已清除；请重新检查并核对。');}
  async function initializeAndSave({quickDefaults=false}={}){
    let info=snapshot.current;let id=revision.current||context.revisionId;
    const project=context.project;
    if(!id||(!info?.setup&&project.status==='pending_activation'&&!project.activeRevisionId)){
      id=id||'draft-'+crypto.randomUUID();
      const result=await client.initialize({revisionId:id,expectedProjectRowVersion:info?.projectRowVersion||project.rowVersion,name:name.trim()||project.name,scheme});
      revision.current=id;info=await client.read(id);setLoaded(info);
    }else if(!info){info=await client.read(id);setLoaded(info);}
    const data=structuredClone(inputRef.current||emptySetup(project.projectId,scheme));data.scheme=scheme;
    if(quickDefaults)for(const source of data.sources){source.remoteAddress=source.remoteAddress.trim();for(const file of source.files){if(file.ioaStart===undefined)file.ioaStart=1;if(file.autoRecognize===undefined)file.autoRecognize=true;}}
    const saved=await client.save({revisionId:id,expectedRevisionRowVersion:info.revisionRowVersion,expectedSetupRowVersion:info.setupRowVersion,setup:data});
    const result=await client.read(id);snapshot.current=result;inputRef.current=editable(result.setup);setLoaded(result);setInput(inputRef.current);setDirty(false);
    callbacks.current.onCommitted?.({revisionId:id,projectName:result.projectName,revisionRowVersion:saved.revisionRowVersion,generated:false});
    return {revisionId:id,expectedRevisionRowVersion:saved.revisionRowVersion,expectedSetupRowVersion:saved.setupRowVersion};
  }
  async function generate(fields,result,stage){
    setMessage(forwardOnly?'正在生成采集通道和逻辑点…':'正在生成通道、逻辑点、设备和画面…');
    await client.generate({...fields,...(stage?{stage}:{}),planSha256:result.planSha256,planToken:result.planToken,planCreatedAtUtc:result.planCreatedAtUtc});
    const info=await client.read(fields.revisionId);setLoaded(info);setInput(editable(info.setup));setDirty(false);setPlan(null);setFailure(false);setPreview(true);setCadOpen(info.setup.drawings.length>0);setMessage(forwardOnly?'工程草稿已生成。发布后开始采集并按已配置的转发目标发送数据。':'工程草稿已生成。');
    callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:true});
    if(!forwardOnly)await loadScenes(info.revisionId);
    return info;
  }
  async function configureSimulation(id){
    const scope={projectId:context.project.projectId,revisionId:id,actorUserId:context.actorUserId,csrfToken:context.csrfToken,epoch:context.epoch};
    const result=await generateSimulationForwarding(scope,simulation);
    if(!current.current)return;
    if(result.status==='existing') {setMessage('采集草稿已生成；已有转发配置，模拟配置未覆盖。');return;}
    setLoaded(previous=>previous?{...previous,revisionRowVersion:result.receipt.revisionRowVersion}:previous);
    const saved=result.destinations?.[0];
    if(saved)setReceiverDrafts(previous=>previous.map(receiver=>receiver.protocol==='simulation'?{...receiver,destinationId:saved.destinationId,key:saved.destinationId,name:saved.name||receiver.name,mappingCount:saved.mappingCount??result.count,newCard:false}:receiver));
    resolveReceiver();
    callbacks.current.onCommitted?.({revisionId:id,projectName:callbacks.current.project?.name,revisionRowVersion:result.receipt.revisionRowVersion,generated:true,forwardingSaved:true});
    setMessage(`已生成采集草稿及 ${result.count} 个模拟转发映射。候选索引仅供本机测试，发布后才会发送。`);
  }
  async function completeQuickPlan(fields,result,publish,receivers,hadSavedForwarding=false){
    const scope={projectId:context.project.projectId,revisionId:fields.revisionId,actorUserId:context.actorUserId,csrfToken:context.csrfToken,epoch:context.epoch,
      isCurrent:()=>current.current&&callbacks.current.project?.projectId===context.project.projectId&&callbacks.current.epoch===context.epoch};
    if(!scope.isCurrent())return '';
    const generated=await generate(fields,result);if(!current.current)return '';
    if(simulationActive){
      try{await configureSimulation(fields.revisionId);}
      catch(error){if(current.current){setFailure(true);setMessage(`采集草稿已生成，但模拟转发未完成：${error.message}。请重新读取工程核对后再试。`);if(error.status===401)callbacks.current.onSessionExpired?.();}}
      return '';
    }
    if(!receivers.length){
      setPreviewEvidence(null);
      let revisionRowVersion=generated.revisionRowVersion,cleared=false;
      if(hadSavedForwarding&&!forwardingUnread){
        try{
          const removed=await clearQuickForwarding(scope);
          if(!current.current)return '';
          if(removed.receipt){revisionRowVersion=removed.receipt.revisionRowVersion;cleared=true;setLoaded(previous=>previous?{...previous,revisionRowVersion,forwardingSaved:false}:previous);}
        }catch(error){error.message=`采集草稿已生成，但删除全部转发目标未完成：${error.message}`;throw error;}
      }
      callbacks.current.onCommitted?.({revisionId:fields.revisionId,projectName:callbacks.current.project?.name,revisionRowVersion,generated:true,forwardingSaved:false,reviewNotes:[...(result.warnings||[]).map(item=>item.message),...(result.files||[]).filter(file=>file.excludedRows>0).map(file=>`${file.sheetName||'点表'}有 ${file.excludedRows} 行因结束行设置或表尾识别未导入，请核对。`)]});
      resolveReceiver();
      setMessage(cleared?`已删除全部转发目标并保存到草稿${publish?'；正在检查并发布采集配置。':'；发布后只采集不转发。'}`
        :forwardingUnread?'已保存采集草稿；现有转发配置未能在本页核对，本次未修改。'
        :`已保存采集草稿${publish?'；本次未配置转发目标，正在检查并发布采集配置。':'；本次未配置转发目标，发布后只连接装置采集。'}`);
      return publish?fields.revisionId:'';
    }
    setMessage('正在生成转发目标的映射…');
    let forwarding;
    try{forwarding=await generateQuickForwarding(scope,receivers,result.candidates);}
    catch(error){error.message=`采集草稿已生成，但转发配置未完成：${error.message}`;throw error;}
    if(!current.current)return '';
    if(forwarding.status==='existing'){setFailure(true);setMessage('采集草稿已生成；已有转发配置包含本页不支持的内容，请删除该目标后重新配置。');return '';}
    setLoaded(previous=>previous?{...previous,revisionRowVersion:forwarding.receipt.revisionRowVersion,forwardingSaved:true}:previous);
    setReceiverDrafts(previous=>{let cursor=0;return previous.map(receiver=>{if(blankReceiver(receiver))return receiver;const destination=forwarding.destinations?.[cursor++];return destination?{...receiver,destinationId:destination.destinationId,key:destination.destinationId,name:destination.name||receiver.name,mappingCount:destination.mappingCount??receiver.mappingCount,newCard:false}:receiver;});});
    setPreviewEvidence({revisionId:fields.revisionId,revisionRowVersion:forwarding.receipt.revisionRowVersion,candidates:result.candidates,monitorIndexes:forwarding.monitorIndexes,files:inputRef.current?.sources.flatMap(source=>source.files.map(file=>({fileId:file.fileId,name:file.name})))||[]});
    callbacks.current.onCommitted?.({revisionId:fields.revisionId,projectName:callbacks.current.project?.name,revisionRowVersion:forwarding.receipt.revisionRowVersion,generated:true,forwardingSaved:true,reviewNotes:[...(result.warnings||[]).map(item=>item.message),...(result.files||[]).filter(file=>file.excludedRows>0).map(file=>`${file.sheetName||'点表'}有 ${file.excludedRows} 行因结束行设置或表尾识别未导入，请核对。`)]});
    resolveReceiver();
    setMessage(`已保存 ${forwarding.count} 条转发映射（${receivers.length} 个目标）${publish?'；正在检查并发布。':'到草稿，尚未运行。'}`);
    return publish?fields.revisionId:'';
  }
  async function saveQuickAndContinue({publish=true}={}){
    if(!client||!forwardOnly||busyRef.current||uncertain||(publish&&callbacks.current.publicationDenied))return;
    const activeReceivers=receiverDrafts.filter(receiver=>!blankReceiver(receiver));
    // `generate()` replaces the loaded setup without the forwarding flag; keep
    // the fact that this revision already had targets before the reload.
    const hadSavedForwarding=snapshot.current?.forwardingSaved===true;
    if(publish&&forwardingUnread&&!activeReceivers.length){
      const proceed=typeof globalThis.confirm==='function'&&globalThis.confirm('现有转发配置未能读取或不受本页支持；发布可能包含未在本页核对的目标和映射。是否继续发布？');
      if(!proceed){setFailure(true);setMessage('已取消发布；请重新读取工程核对现有转发配置。');return;}
    }
    // Removing every saved target is an explicit delete: never take the
    // "publish the saved revision as-is" shortcut in that case.
    if(publish&&!simulationActive&&!(snapshot.current?.forwardingSaved===true&&!activeReceivers.length)&&canReviewSavedForwardSetup({loaded:snapshot.current,revisionId:context.revisionId,dirty,receiverPending,uncertain,pending:cadPending||runtimePending||quickForwardPending||statePageDirty||stateSaveUnknown||stateApplyPending||stateExternalPending,forwardingRequired:activeReceivers.length>0})){
      callbacks.current.onGenerateAndRun?.(context.revisionId);return;
    }
    const sources=inputRef.current?.sources||[];
    if(!sources.length||sources.some(source=>!source.files.length)){setFailure(true);setMessage('请为每个采集装置选择点表。');return;}
    if(forwardOnly&&sources.some(source=>source.files.length>1)){setFailure(true);setMessage('一个采集装置只能使用一个点表；请移除多余点表或为其他点表添加采集通道。');return;}
    if(sources.some(source=>source.files.some(file=>file.ioaStart!==undefined&&(!Number.isInteger(file.ioaStart)||file.ioaStart<1||file.ioaStart>16777215)))){setFailure(true);setMessage('信息体起始地址须为 1 到 16777215 的整数。');return;}
    if(sources.some(source=>source.files.some(file=>file.dataEndRow!==undefined&&(!Number.isInteger(file.dataEndRow)||file.dataEndRow<=file.headerRow||file.dataEndRow>11000)))){setFailure(true);setMessage('数据结束行须在表头行之后，且不超过 11000。');return;}
    if(sources.some(source=>{const address=source.remoteAddress.trim();return !hostValid(address)||(!address.includes(':')&&!/^\d+(?:\.\d+){3}$/.test(address));})){setFailure(true);setMessage('请填写有效的装置 IP 地址。');return;}
    if(forwardingUnsupported&&activeReceivers.length){setFailure(true);setMessage(`${forwardingUnsupported} 请删除现有目标后重新配置，或只采集。`);return;}
    if(simulationActive&&(activeReceivers.length!==1||activeReceivers[0].protocol!=='simulation')){setFailure(true);setMessage('本机模拟只能配置一个转发目标，且不能与其他目标同时使用。');return;}
    for(const receiver of activeReceivers){
      if(receiver.protocol==='iec104Server'){
        if(!literalIp(receiver.listenAddress.trim())||!Number.isInteger(receiver.port)||receiver.port<1||receiver.port>65535||!Number.isInteger(receiver.commonAddress)||receiver.commonAddress<1||receiver.commonAddress>65535){setFailure(true);setMessage('请填写有效的 IEC 104 本机监听 IP、端口和公共地址。');return;}
      }else if(receiver.protocol==='udpSender'){
        if(!literalIp(receiver.remoteAddress.trim())||!Number.isInteger(receiver.remotePort)||receiver.remotePort<1||receiver.remotePort>65535||!Number.isInteger(receiver.stationId)||receiver.stationId<0||receiver.stationId>65535){setFailure(true);setMessage('请填写有效的接收端 IP 地址、端口和站号。');return;}
      }
    }
    busyRef.current=true;setBusy(true);setFailure(false);setMessage('正在保存点表、装置地址和转发目标…');
    let runRevision='';
    try{const fields=await initializeAndSave({quickDefaults:true});const result=await client.plan(fields);if(!current.current)return;setPlan(result);
      const excludedWarnings=(result.files||[]).filter(file=>Number.isInteger(file.excludedRows)&&file.excludedRows>0).map(file=>{
        const source=inputRef.current?.sources?.find(item=>item.channelId===file.channelId);
        const inputFile=source?.files?.find(item=>item.fileId===file.fileId);
        const label=[inputFile?.name||'点表',file.sheetName].filter(Boolean).join(' · ');
        return {message:`${label}有 ${file.excludedRows} 行因结束行设置或表尾识别未导入，请核对是否需要采集。`};
      });
      setQuickWarnings([...(result.warnings||[]),...excludedWarnings]);
      if(!result.ready){setDetails(true);setFailure(true);setMessage((result.issues||[]).some(issue=>issue.code==='ROW_LIMIT')?'采集资料已保存；全部点表超过快捷生成 40000 行，请减少点表或拆分工程后重新发布。':`点表和地址已保存，但有 ${result.issueCount} 项需要核对，尚未生成采集点。`);return;}
      const unsupported=activeReceivers.length?unsupportedQuickCandidates(result.candidates):[];
      if(unsupported.length){setFailure(true);setMessage(`有 ${unsupported.length} 个点的类型不支持快捷转发（例如 ${unsupported.slice(0,3).map(item=>`${item?.name||'未命名'} 第 ${item?.row||'?'} 行`).join('、')}）。尚未生成草稿，请修正点表或只采集。`);return;}
      const receivers=activeReceivers.map(receiver=>({...receiver,remoteAddress:receiver.remoteAddress.trim(),listenAddress:receiver.listenAddress.trim()}));
      if(!completeAddressSamples(result,inputRef.current))throw Error('未取得完整的地址样例，请重新检查点表；尚未生成或发布。');
      runRevision=await completeQuickPlan(fields,result,publish,receivers,hadSavedForwarding);
    }
    catch(error){errorMessage(error);}finally{if(current.current){busyRef.current=false;setBusy(false);if(runRevision){callbacks.current.onPendingChange?.(false);callbacks.current.onGenerateAndRun?.(runRevision);}}}
  }
  async function saveCentralInputs(){
    if(!client||scheme!=='central'||busyRef.current||uncertain||(business&&scheme!==business))return;
    busyRef.current=true;setBusy(true);setFailure(false);setMessage('正在保存采集资料…');
    try{await initializeAndSave();if(!current.current)return;setPlan(null);setMessage('集控资料已保存，可分批检查。尚未生成点位或发布。');}
    catch(error){errorMessage(error);}finally{if(current.current){busyRef.current=false;setBusy(false);}}
  }
  async function check(event){event?.preventDefault();if(forwardOnly){await saveQuickAndContinue({publish:false});return;}if(!client||!scheme||busyRef.current||uncertain||(business&&scheme!==business))return;
    busyRef.current=true;setBusy(true);setFailure(false);setMessage('正在保存资料并检查点表…');
    try{const fields=await initializeAndSave();const result=await client.plan(fields);if(!current.current)return;setPlan(result);
      if(result.ready)await generate(fields,result);else{setDetails(true);setFailure(true);setMessage(`有 ${result.issueCount} 项需要补充，已定位到相关来源。资料已保存，可稍后继续。`);}}
    catch(error){errorMessage(error);}finally{if(current.current){busyRef.current=false;setBusy(false);}}
  }
  async function loadScenes(id=revision.current){
    const sc=createScreenClient({projectId:context.project.projectId,revisionId:id});const result=await sc.list(false);if(!current.current)return;setScenes(result.screens);
    if(result.screens.length){const first=await sc.get(result.screens[0].screenId,false);if(current.current)setScene(first.scene);}
  }
  async function selectScene(id){if(busyRef.current)return;busyRef.current=true;setBusy(true);try{const result=await createScreenClient({projectId:context.project.projectId,revisionId:revision.current}).get(id,false);if(current.current)setScene(result.scene);}catch(error){errorMessage(error);}finally{busyRef.current=false;setBusy(false);}}
  async function generateLayout(){if(!client||busyRef.current||dirty||uncertain)return;busyRef.current=true;setBusy(true);setFailure(false);setMessage('正在从图纸提取建筑轮廓并生成临时设备位置…');try{
    const state=await client.read(revision.current),fields={revisionId:state.revisionId,expectedRevisionRowVersion:state.revisionRowVersion,expectedSetupRowVersion:state.setupRowVersion};
    const result=await client.plan({...fields,stage:'layout'});if(!result.ready)throw Error(result.issues.map(issue=>issue.message).slice(0,3).join('；'));
    await generate(fields,result,'layout');setPlacementReference(null);setCadOpen(true);setMessage('轮廓平面与临时布点已保存到草稿；待定位设备可直接拖动调整。');
  }catch(error){errorMessage(error);}finally{busyRef.current=false;if(current.current)setBusy(false);}}
  function resolve(key,value){const data=structuredClone(inputRef.current);if(value==='')delete data.resolutions[key];else data.resolutions[key]=value;edit(data);}
  function clearAddressConfirmations(){if(disabled||!inputRef.current)return;const data=structuredClone(inputRef.current);if(!clearSequentialResolutions(data))return;inputRef.current=data;edit(data);void check();}
  function requestPublish(){callbacks.current.onPublish?.();}
  function locateSource(channelId){setDetails(true);requestAnimationFrame(()=>{const node=sourceRefs.current.get(channelId);node?.scrollIntoView({block:'start',behavior:'smooth'});node?.focus({preventScroll:true});});}
  const project=context.project,ready=!!project&&!context.loading;
  const initial=project?.status==='pending_activation'&&!project?.activeRevisionId&&!loaded?.setup;
  const data=input||emptySetup(project?.projectId||'',scheme);
  const readyForConfirmation=completeAddressSamples(plan,data);
  const displayedSources=forwardOnly&&!data.sources.length?[pendingQuickSource.current]:data.sources;
  const disabled=busy||inspectionBusy||context.locked||uncertain||cadPending||runtimePending;
  const quickActionBlocked=disabled||!data.sources.length||data.sources.some(source=>!source.files.length);
  const pdfStructure=!!loaded?.setup?.auxiliaryDraft&&loaded.setup.drawings.some(f=>f.format==='pdf');
  const needsDraft=project?.activeRevisionId&&!context.revisionId;
  const chooseDraft=!context.revisionId&&context.drafts?.length>0&&(context.drafts.length>1||context.draftMore);
  const runtimeTarget=context.runtimeReference&&!context.runtimeReference.destinationId?runtimeFocus(context.runtimeReference,{projectId:context.project?.projectId,activeRevisionId:context.project?.activeRevisionId,channels:data.sources}):null;
  useEffect(()=>{
    if(runtimeTarget?.status!=='found'||busy||!context.visible)return;
    const element=sourceRefs.current.get(context.runtimeReference.channelId);
    if(element){element.scrollIntoView({block:'center',behavior:'auto'});element.focus({preventScroll:true});}
  },[context.runtimeReference?.nonce,loaded?.revisionId,busy,context.visible]);
  const sourceFields=<>
          {!forwardOnly&&<div className="ps-field"><label htmlFor="ps-files">点表文件 <span className="ps-required">必填</span></label><div className="ps-upload"><strong>选择一个或多个点表</strong><p>首次批量选择的每个文件各建一条采集通道；同一装置的分表可在通道内追加。</p><input id="ps-files" type="file" multiple accept=".csv,.tsv,.xls,.xlsx,.txt" disabled={disabled} onChange={e=>{void addFiles([...e.target.files]);e.target.value='';}}/><small>UTF-8 CSV / TSV、XLS / XLSX、分隔文本 TXT · 单文件 2 MiB · {scheme==='central'?'大批量资料请使用分批检查和候选提交':'本次最多 40000 行'}。TXT 须使用逗号或制表符分隔，表头分隔符应唯一。</small></div></div>}
          <section className={forwardOnly?"quick-region quick-acquisition-region":undefined} aria-label={forwardOnly?"采集区域":undefined}><div className="quick-region-heading" hidden={!forwardOnly}><div><h2>采集区域</h2><p>接入现场装置，导入点表并填写装置地址。</p></div><span>{displayedSources.length} 个采集通道</span></div>
          {displayedSources.map((source,index)=><section className={`ps-source${runtimeTarget?.status==='found'&&context.runtimeReference.channelId===source.channelId?' ps-runtime-target':''}`} key={source.channelId} ref={node=>{if(node)sourceRefs.current.set(source.channelId,node);else sourceRefs.current.delete(source.channelId);}} tabIndex={-1} aria-label={`采集来源 ${index+1}`}><div className="ps-source-title"><InlineName value={source.name} prefix={`装置 ${index+1}`} label={`装置 ${index+1}`} disabled={disabled} onCommit={value=>sourceEdit(index,'name',value)}/><span>{source.files.length} 份点表</span>{!forwardOnly&&!!data.sources[index]&&<button type="button" disabled={disabled} onClick={()=>removeSource(index)}>移除来源</button>}{forwardOnly&&!!data.sources[index]&&<button type="button" disabled={disabled} onClick={()=>removeSource(index)}>移除采集通道</button>}</div>
            <div className={forwardOnly?"quick-setup-row":"ps-source-files"}>{forwardOnly&&<div className="quick-setup-row-title"><span className="quick-setup-icon quick-setup-icon-file"><FileText size={25}/></span><div><h3>点表文件</h3><p>选择对应装置点表，后续核对地址和类型。</p></div></div>}<div className={forwardOnly?"quick-setup-row-content":"ps-source-files-content"}>
            <div className="ps-files">{source.files.map((f,j)=><div key={f.fileId}><span>{f.name}</span><label className="ps-file-action">替换点表<input aria-label={`替换 ${f.name}`} type="file" accept=".csv,.tsv,.xls,.xlsx,.txt" disabled={disabled} onChange={e=>{void replaceFile(e.target.files[0],index,j);e.target.value='';}}/></label><button type="button" disabled={disabled} onClick={()=>removeFile(index,j)}>移除</button></div>)}</div>
            {forwardOnly&&source.files.map((f,j)=>{const spreadsheet=['xls','xlsx'].includes(f.format);const evidence=plan?.files.find(e=>e.fileId===f.fileId);return <details className="ps-quick-sheet" key={f.fileId} open={details&&plan?.issues.some(issue=>issue.fileId===f.fileId)||undefined}><summary>{source.files.length>1?`${f.name} · `:''}点表高级设置（可选）</summary>
              <strong>{f.name}</strong><div className="ps-grid">{spreadsheet&&<label>工作表{evidence?.sheets?.length?<select aria-label={`${f.name} 工作表`} value={f.sheetName} disabled={disabled} onChange={e=>fileEdit(index,j,'sheetName',e.target.value)}><option value="">{evidence.sheets.length===1?`自动选择唯一工作表：${evidence.sheets[0].name}`:'请选择工作表'}</option>{f.sheetName&&!evidence.sheets.some(s=>s.name===f.sheetName)&&<option value={f.sheetName}>{f.sheetName}（未找到）</option>}{evidence.sheets.map(s=><option key={s.name} value={s.name}>{s.name}</option>)}</select>:<input aria-label={`${f.name} 工作表`} value={f.sheetName} disabled={disabled} placeholder="检查后显示可选工作表" onChange={e=>fileEdit(index,j,'sheetName',e.target.value)}/>}</label>}<label>表头行<input aria-label={`${f.name} 表头行`} type="number" min="1" max="1000" value={f.headerRow} disabled={disabled} onChange={e=>fileEdit(index,j,'headerRow',Number(e.target.value))}/></label><label>数据结束行（可选）<input aria-label={`${f.name} 数据结束行`} type="number" min={f.headerRow+1} max="11000" value={f.dataEndRow??''} disabled={disabled} placeholder="留空则读取到表尾" onChange={e=>fileEdit(index,j,'dataEndRow',e.target.value===''?undefined:Number(e.target.value))}/></label>{f.ioaStart!==undefined?<label>信息体起始地址<input aria-label={`${f.name} 信息体起始地址`} type="number" min="1" max="16777215" step="1" required value={f.ioaStart} disabled={disabled} onChange={e=>fileEdit(index,j,'ioaStart',e.target.value===''?'':Number(e.target.value))}/></label>:<div><span>旧点表未启用顺序编号</span><button type="button" disabled={disabled} onClick={()=>fileEdit(index,j,'ioaStart',1)}>启用从 1 顺序编号</button></div>}</div>
              {spreadsheet&&<small>{!evidence?.sheets?.length?'先点击“检查并生成工程”读取工作表；多工作表文件需要选择后重新检查。':evidence.sheets.length>1?'每份文件处理一张工作表；选择后重新检查。如需其他工作表，请追加同一文件。':'表头默认为第 1 行，如列名不在第 1 行请修改后重新检查。'}</small>}
              <label><input type="checkbox" checked={!f.autoRecognize} disabled={disabled} onChange={e=>fileEdit(index,j,'autoRecognize',!e.target.checked)}/>分批检查使用本份明确的表头和工作表</label><small>每份点表按非空数据行顺序编号，备用行也占号；点表中的信息体地址列和字段默认值优先。请核对实际装置的地址规则；同一装置多份点表的地址不能重复。</small><small>结束行按表格行号填写并包含该行；表尾有编制、审核等内容时，请按点表核对后填写。重新导入或调整行顺序可能改变地址，请复核。</small>
            </details>;})}
            {(!forwardOnly||!source.files.length)&&<label className="ps-file-action">{forwardOnly?'选择该装置的点表':source.files.length?'＋ 为此装置追加点表':'选择该装置的点表'}<input aria-label={`装置 ${index+1} 的点表`} type="file" multiple={!forwardOnly} accept=".csv,.tsv,.xls,.xlsx,.txt" disabled={disabled} onChange={e=>{void addFiles([...e.target.files],index);e.target.value='';}}/></label>}
            {forwardOnly&&<small>一个采集装置只能使用一份点表。支持 CSV / TSV / XLS / XLSX / TXT，单文件 2 MiB；单份点表最多 10000 行，全部合计最多 40000 行。</small>}
            </div></div>
            {forwardOnly&&<><div className="quick-setup-row"><div className="quick-setup-row-title"><span className="quick-setup-icon"><DesktopTower size={25}/></span><div><h3>采集装置</h3><p>填写采集装置地址，用于获取现场数据。</p></div></div><div className="quick-setup-row-content"><div className="quick-forward-fields quick-acquisition-fields"><label>采集协议<select aria-label={`${source.name}采集协议`} title={source.protocolId==='iec104'?'IEC 60870-5-104 客户端：连接采集装置获取数据':source.protocolId==='iec61850'?'IEC 61850：快捷配置暂不支持':source.protocolId==='modbus-tcp'?'Modbus TCP：快捷配置暂不支持':'其他采集协议：快捷配置暂不支持'} value={source.protocolId} disabled={disabled} onChange={event=>sourceEdit(index,'protocolId',event.target.value)}><option value="iec104" title="IEC 60870-5-104 客户端：连接采集装置获取数据">104</option><option value="iec61850" title="IEC 61850：快捷配置暂不支持" disabled>61850（暂不支持）</option><option value="modbus-tcp" title="Modbus TCP：快捷配置暂不支持" disabled>Modbus TCP（暂不支持）</option><option value="other" title="其他采集协议：快捷配置暂不支持" disabled>其他（暂不支持）</option></select></label><label>装置 IP 地址<input aria-label={`${source.name}装置 IP 地址`} value={source.remoteAddress} maxLength={253} placeholder="填写现场采集装置地址" disabled={disabled} onChange={event=>sourceEdit(index,'remoteAddress',event.target.value)}/></label></div><small>{source.protocolId==='iec104'?`端口 ${source.port||'从点表读取'} · 公共地址 ${source.commonAddress||'从点表读取'}`:'当前协议不支持快捷生成，请核对或选择 IEC 104。'}</small><details className="ps-quick-sheet"><summary>连接高级设置</summary><div className="quick-forward-fields"><label>端口<input aria-label={`${source.name}端口`} type="number" min="0" max="65535" value={source.port||''} placeholder="例如 2404" disabled={disabled} onChange={event=>sourceEdit(index,'port',Number(event.target.value))}/></label><label>公共地址<input aria-label={`${source.name}公共地址`} type="number" min="0" max="65535" value={source.commonAddress||''} placeholder="例如 1" disabled={disabled} onChange={event=>sourceEdit(index,'commonAddress',Number(event.target.value))}/></label></div><small>清空后检查时尝试从点表读取。</small></details></div></div></>}
{(!forwardOnly||source.files.length>0||details&&plan?.issues.some(issue=>issue.channelId===source.channelId))&&<details open={details&&plan?.issues.some(issue=>issue.channelId===source.channelId)||undefined}><summary>{forwardOnly?'字段映射与默认值（可选）':'通道参数与点表映射'}{details&&plan?.issues.some(issue=>issue.channelId===source.channelId)?' · 请补充检查提示中的项目':''}</summary><fieldset disabled={disabled}>{!forwardOnly&&<p>此处明确填写的连接参数优先于点表；留空则从点表读取。</p>}{!forwardOnly&&<div className="ps-grid">
              {!forwardOnly&&<><label>通道名称<input maxLength={128} value={source.name} onChange={e=>sourceEdit(index,'name',e.target.value)}/></label><label>厂家 / 来源<input maxLength={128} value={source.vendor} onChange={e=>sourceEdit(index,'vendor',e.target.value)}/></label></>}
              {!forwardOnly&&<label>采集协议<select value={source.protocolId} onChange={e=>sourceEdit(index,'protocolId',e.target.value)}><option value="iec104">IEC 60870-5-104</option><option value="iec61850">IEC 61850（自动生成待支持）</option><option value="modbus-tcp">Modbus TCP（自动生成待支持）</option><option value="other">其他（手工配置）</option></select></label>}
              <label>采集节点<select value={source.nodeId} onChange={e=>sourceEdit(index,'nodeId',e.target.value)}><option value="">从点表读取 / 唯一节点自动匹配</option>{loaded?.nodeIds.map(n=><option key={n} value={n}>{n}</option>)}</select></label>
              {!forwardOnly&&<><label>装置 IP 地址<input value={source.remoteAddress} maxLength={253} placeholder="从点表读取或在此填写" onChange={e=>sourceEdit(index,'remoteAddress',e.target.value)}/></label>
              <label>端口<input type="number" min="0" max="65535" value={source.port||''} placeholder="例如 2404" onChange={e=>sourceEdit(index,'port',Number(e.target.value))}/></label>
              <label>公共地址<input type="number" min="0" max="65535" value={source.commonAddress||''} placeholder="例如 1" onChange={e=>sourceEdit(index,'commonAddress',Number(e.target.value))}/></label></>}
              <label>装置时区<input value={source.stationTimeZone} maxLength={128} placeholder="例如 Asia/Shanghai" onChange={e=>sourceEdit(index,'stationTimeZone',e.target.value)}/></label>
              {!forwardOnly&&<><label>默认设备编码<input value={source.equipmentCode} maxLength={128} placeholder="点表没有设备列时填写" onChange={e=>sourceEdit(index,'equipmentCode',e.target.value)}/></label><label>默认设备名称<input value={source.equipmentName} maxLength={128} onChange={e=>sourceEdit(index,'equipmentName',e.target.value)}/></label>
              <label>默认设备类别<select value={source.category} onChange={e=>sourceEdit(index,'category',e.target.value)}>{categories.filter(([key])=>!forwardOnly||key==='general'||key===source.category).map(([key,label])=><option key={key} value={key}>{label}</option>)}</select></label><label>站点编码<input maxLength={128} value={source.stationCode} onChange={e=>sourceEdit(index,'stationCode',e.target.value)}/></label><label>站点名称<input maxLength={128} value={source.stationName} onChange={e=>sourceEdit(index,'stationName',e.target.value)}/></label></>}
            </div>}{source.files.map((f,j)=>{const evidence=plan?.files.find(e=>e.fileId===f.fileId);const fileHasIssue=details&&plan?.issues.some(issue=>issue.fileId===f.fileId);return <details key={f.fileId} className="ps-mapping" open={fileHasIssue||undefined}><summary>{f.name}{forwardOnly?'':' · 字段映射与默认值'}{fileHasIssue?' · 请核对':''}</summary>{(!forwardOnly||!['xls','xlsx'].includes(f.format))&&<div className="ps-grid"><label>表头行<input type="number" min="1" max="1000" value={f.headerRow} onChange={e=>fileEdit(index,j,'headerRow',Number(e.target.value))}/></label>{['xls','xlsx'].includes(f.format)&&<label>工作表名称{evidence?.sheets?.length?<select value={f.sheetName} onChange={e=>fileEdit(index,j,'sheetName',e.target.value)}><option value="">{evidence.sheets.length===1?`自动选择唯一工作表：${evidence.sheets[0].name}`:'请选择工作表'}</option>{f.sheetName&&!evidence.sheets.some(s=>s.name===f.sheetName)&&<option value={f.sheetName}>{f.sheetName}（未找到）</option>}{evidence.sheets.map(s=><option key={s.name} value={s.name}>{s.name}</option>)}</select>:<input value={f.sheetName} placeholder="检查后可选择工作表" onChange={e=>fileEdit(index,j,'sheetName',e.target.value)}/>}</label>}</div>}{!forwardOnly&&evidence?.sheets?.length>1&&<p>每份文件只处理选择的一张工作表；如需其他工作表，请再追加同一文件并分别选择。</p>}<PointTableSample evidence={evidence}/><div className="ps-map-table"><table><thead><tr><th>字段</th><th>点表列（留空为自动识别）</th><th>缺省值（点表未提供时使用）</th></tr></thead><tbody>{Object.entries(columns).map(([key,label])=><tr key={key}><th scope="row">{label}</th><td><select aria-label={`${label}列`} value={f.mapping[key]??''} onChange={e=>{const mapping={...f.mapping};if(e.target.value==='')delete mapping[key];else mapping[key]=Number(e.target.value);fileEdit(index,j,'mapping',mapping);}}><option value="">自动识别</option><option value="-1">忽略点表列，使用默认值</option>{evidence?.headers?.map(h=><option key={h.index} value={h.index}>{h.index+1}. {h.name}</option>)}</select></td><td><input aria-label={`${label}默认值`} maxLength={256} value={f.defaults[key]||''} onChange={e=>fileEdit(index,j,'defaults',{...f.defaults,[key]:e.target.value})}/></td></tr>)}</tbody></table></div></details>;})}</fieldset></details>}
          </section>)}

          {forwardOnly&&<button type="button" className="quick-add-card" disabled={disabled||data.sources.length>=setupInputLimits(scheme).sources} onClick={addSource}>＋ 添加采集通道</button>}
          </section>
          {forwardOnly&&<section className="quick-region quick-forwarding-region" aria-label="转发区域">
            <div className="quick-region-heading"><div><h2>转发区域</h2><p>填写上级系统或接收端地址；可添加多个目标，也可保留空白只采集不转发。</p><small>“全部采集点”按当前草稿点位数统计；每个目标都会映射全部采集点{(dirty||receiverPending)?'（统计基于上次保存）':''}。</small></div><span>{receiverDrafts.length} 个转发目标</span></div>
            {forwardingUnsupported&&<div className="ps-message ps-error" role="alert"><span>{forwardingUnsupported} {forwardingReadFailed?'请重新读取工程核对现有转发配置。':'请清除现有配置后按快捷方式重新配置，或只采集。'}</span>{!forwardingReadFailed&&<button type="button" disabled={disabled||quickForwardPending} onClick={()=>void clearUnsupportedForwarding()}>{quickForwardPending?'清除中…':'清除现有转发配置'}</button>}</div>}
            {receiverDrafts.map((receiver,index)=>{
              const totalPoints=loaded?.pointCount||0;
              const mapped=receiver.mappingCount||0;
              return <section className="ps-source quick-forward-card" key={receiver.key} aria-label={`转发目标 ${index+1}`}>
              <div className="ps-source-title"><InlineName value={receiver.name} prefix={`目标 ${index+1}`} label={`转发目标 ${index+1}`} disabled={disabled} onCommit={value=>editReceiver(index,{name:value})}/><span>{receiver.destinationId?'已保存':'新目标'} · {receiver.protocol==='iec104Server'?'IEC 104':receiver.protocol==='simulation'?'本机模拟':'UDP'}</span>{(receiverDrafts.length>1||!!receiver.destinationId)&&<button type="button" disabled={disabled} onClick={()=>removeReceiver(index)}>移除目标</button>}</div>
              <div className="quick-setup-row"><div className="quick-setup-row-title"><span className="quick-setup-icon quick-setup-icon-file"><FileText size={25}/></span><div><h3>转发映射</h3><p>本目标转发的采集点与输出映射。</p></div></div><div className="quick-setup-row-content">
                <div className="quick-forward-mapping-summary">
                  {totalPoints?<><span>全部采集点 {totalPoints} 个</span>{receiver.destinationId?<span className="quick-forward-mapping-count">已映射 {mapped} 条</span>:<span className="quick-forward-mapping-muted">保存草稿后生成全部映射</span>}{receiver.destinationId&&mapped>totalPoints&&<span className="quick-forward-mapping-warn" title="映射多于当前采集点，可能包含已移除的点">映射多于当前点数，请核对</span>}{receiver.destinationId&&mapped<totalPoints&&<span className="quick-forward-mapping-muted">保存后补齐到 {totalPoints} 条</span>}</>:<span className="quick-forward-mapping-muted">尚未生成采集点</span>}
                </div>
              </div></div>
              <div className="quick-setup-row"><div className="quick-setup-row-title"><span className="quick-setup-icon"><HardDrives size={25}/></span><div><h3>转发目标</h3><p>选择协议并配置连接。</p></div></div><div className="quick-setup-row-content">
                <div className="quick-forward-fields quick-acquisition-fields"><label>转发协议<select aria-label={`转发目标 ${index+1} 协议`} title={receiver.protocol==='iec104Server'?'IEC 60870-5-104 服务端：监听本机地址，由上级系统连接':receiver.protocol==='udpSender'?'UDP 点值转发：向接收端地址发送数据':'本机 UDP 模拟：向本机模拟接收器发送数据'} value={receiver.protocol} disabled={disabled||!!receiver.destinationId} onChange={e=>editReceiver(index,{protocol:e.target.value})}><option value="udpSender" title="UDP 点值转发：向接收端地址发送数据">UDP</option><option value="iec104Server" title="IEC 60870-5-104 服务端：监听本机地址，由上级系统连接">104</option>{simulation&&<option value="simulation" title="本机 UDP 模拟：向本机模拟接收器发送数据">本机模拟</option>}</select></label>{receiver.protocol==='iec104Server'&&<label>本机监听 IP<input aria-label={`转发目标 ${index+1} 本机监听 IP`} value={receiver.listenAddress} maxLength={128} disabled={disabled} onChange={e=>editReceiver(index,{listenAddress:e.target.value})}/></label>}{receiver.protocol==='udpSender'&&<label>接收端 IP 地址<input aria-label={`转发目标 ${index+1} 接收端 IP 地址`} value={receiver.remoteAddress} maxLength={128} placeholder="例如 192.168.1.20" disabled={disabled} onChange={e=>editReceiver(index,{remoteAddress:e.target.value})}/></label>}</div>
                {receiver.protocol==='udpSender'?<><small>UDP 端口 {receiver.remotePort} · 站号 {receiver.stationId}{blankReceiver(receiver)?' · 未填写接收端地址时本次只采集不转发':''}</small><details className="ps-quick-sheet"><summary>连接高级设置</summary><div className="quick-forward-fields"><label>UDP 接收端口<input aria-label={`转发目标 ${index+1} UDP 接收端口`} type="number" min="1" max="65535" value={receiver.remotePort} disabled={disabled} onChange={e=>editReceiver(index,{remotePort:e.target.value===''?'':Number(e.target.value)})}/></label><label>报文站号<input aria-label={`转发目标 ${index+1} 报文站号`} type="number" min="0" max="65535" value={receiver.stationId} disabled={disabled} onChange={e=>editReceiver(index,{stationId:e.target.value===''?'':Number(e.target.value)})}/></label></div><small>点号优先取自点表；未提供时自动分配，后续修改保留已有索引。</small></details></>:receiver.protocol==='iec104Server'?<><small>端口 {receiver.port} · 公共地址 {receiver.commonAddress}。上级连接本机监听地址，127.0.0.1 仅供本机测试。</small><details className="ps-quick-sheet"><summary>连接高级设置</summary><div className="quick-forward-fields"><label>监听端口<input aria-label={`转发目标 ${index+1} 监听端口`} type="number" min="1" max="65535" value={receiver.port} disabled={disabled} onChange={e=>editReceiver(index,{port:e.target.value===''?'':Number(e.target.value)})}/></label><label>转发公共地址<input aria-label={`转发目标 ${index+1} 转发公共地址`} type="number" min="1" max="65535" value={receiver.commonAddress} disabled={disabled} onChange={e=>editReceiver(index,{commonAddress:e.target.value===''?'':Number(e.target.value)})}/></label></div><small>新映射沿用采集 IOA，发布前请核对完整映射。仅支持单点和实数遥测，遥控关闭。</small></details></>:<small>本机模拟将使用 127.0.0.1:{simulation?.remotePort}，索引仅供测试。</small>}
              </div></div>
            </section>;})}
            <button type="button" className="quick-add-card" disabled={disabled||receiverDrafts.length>=100} onClick={addReceiver}>＋ 添加转发目标</button>
          </section>}</>;
  const stateSaveKey=()=>`state-defaults-save:${context.actorUserId||''}:${context.project?.projectId}:${revision.current}`;
  function rememberStateSave(pending){rememberPendingWrite(stateSaveKey(),pending);setStateSaveUnknown(pending);}
  async function finishStateSave(pending) {
    const operationId=pending.operationId;
    const receipt=await client.operation(operationId);
    if(receipt.operationId!==operationId||receipt.revisionId!==revision.current||receipt.action!=='save')throw Error('原操作凭证不匹配，保存结果仍待核验。');
    const result=await client.read(revision.current);
    if(!current.current)return;
    clearPendingWrite(stateSaveKey(),pending);
    setLoaded(result);setInput(editable(result.setup));setDirty(false);setStatePageDirty(false);setStateSaveUnknown(null);setUncertain(false);setStatePage(false);setFailure(false);
    setMessage('状态含义预设已保存到草稿；新点生成并发布后生效，已有点保持原设置。');
    callbacks.current.onCommitted?.({revisionId:result.revisionId,projectName:result.projectName,revisionRowVersion:result.revisionRowVersion,generated:false});
  }
  async function saveStateDefaults(stateDefaults) {
    if(!loaded?.setup||!revision.current||busyRef.current||stateSaveUnknown||context.locked||uncertain)return;
    busyRef.current=true;setBusy(true);setFailure(false);setMessage('正在保存状态含义预设…');let receipt;
    try {
      await withPendingWriteLock(`state-defaults:${context.project.projectId}:${revision.current}`,async()=>{
        if(readPendingWrite(stateSaveKey())||readPendingWrite(`state-defaults-unknown:${context.actorUserId||''}:${context.project.projectId}:${revision.current}`))throw Error('已有待核查写入，请先核查原操作。');
        const setup={...structuredClone(inputRef.current),stateDefaults};
        const pending={operationId:'op-'+crypto.randomUUID()};
        rememberStateSave(pending);
        try {receipt=await client.save({revisionId:revision.current,expectedRevisionRowVersion:loaded.revisionRowVersion,expectedSetupRowVersion:loaded.setupRowVersion,setup,operationId:pending.operationId});}
        catch(error) {
          if(!unknownWriteStatus(error)&&!error.operationId){clearPendingWrite(stateSaveKey(),pending);setStateSaveUnknown(null);}
          throw error;
        }
        if(!current.current)return;
        await finishStateSave(pending);
      });
    } catch(error) {
      if(!current.current)return;
      errorMessage(error);
    } finally {if(current.current){busyRef.current=false;setBusy(false);}}
  }
  async function reconcileStateDefaults() {
    if(!stateSaveUnknown||busyRef.current)return;
    busyRef.current=true;setBusy(true);
    try{await withPendingWriteLock(`state-defaults:${context.project.projectId}:${revision.current}`,async()=>{const pending=readPendingWrite(stateSaveKey());if(!pending||JSON.stringify(pending)!==JSON.stringify(stateSaveUnknown)||pending.corrupt)throw Error('待核查记录已变化或无法读取。');await finishStateSave(pending);});}catch(error){errorMessage(error);}finally{if(current.current){busyRef.current=false;setBusy(false);}}
  }
  if(!context.visible)return null;
  const advancedActionTarget=typeof document==='undefined'?null:document.getElementById('engineering-state-defaults-action');
  const inlineState=!!(advancedActionTarget&&context.singlePage);
  const stateEditor=statePage&&<StateDefaultsPage inline={inlineState} value={data.stateDefaults} onBack={()=>{setStatePage(false);setStatePageDirty(false);setMessage('');setFailure(false);}} onDirty={setStatePageDirty} onSave={saveStateDefaults} busy={busy||context.locked} unknown={!!stateSaveUnknown} onReconcile={reconcileStateDefaults} message={message} failure={failure} applyPending={stateApplyPending}>
    <StateDefaultsApply recoveryVersion={stateStorageVersion} context={{projectId:project.projectId,actorUserId:context.actorUserId,csrfToken:context.csrfToken,onSessionExpired:context.onSessionExpired}} setupClient={client} revisionId={revision.current} revisionRowVersion={loaded.revisionRowVersion} setupRowVersion={loaded.setupRowVersion} disabled={busy||context.locked||uncertain||statePageDirty||!!stateSaveUnknown} onPending={setStateApplyPending} onChanged={async()=>{const latest=await client.read(revision.current);if(!current.current)return;setLoaded(latest);setInput(editable(latest.setup));callbacks.current.onCommitted?.({revisionId:latest.revisionId,projectName:latest.projectName,revisionRowVersion:latest.revisionRowVersion,generated:false});}}/>
  </StateDefaultsPage>;
  if(statePage&&!inlineState)return stateEditor;
  if(business&&scheme&&scheme!==business)return <section className="project-setup"><h1>当前工程类型与所选业务不一致</h1><p>请选择其他工程或联系管理员核对当前业务设置。已有工程类型与配置保持原样。</p>{context.projects?.length>1&&<label>当前工程<select value={project?.projectId||''} onChange={e=>context.onProjectChange?.(e.target.value)}>{context.projects.map(p=><option key={p.projectId} value={p.projectId}>{p.name}</option>)}</select></label>}<button type="button" disabled={disabled} onClick={()=>context.onAdvanced?.('acquisition')}>查看公共采集配置</button></section>;
  if(ready&&!chooseDraft&&!needsDraft&&!preview&&scheme==='auxiliary'&&(!loaded?.setup||loaded.setup.auxiliaryDraft||(!loaded.setup.sources.length&&!loaded.setup.drawings.length&&!loaded.generationCurrent)))return <AuxiliaryCreation context={context} initialState={loaded} onBack={()=>{setScheme('');setInput(null);}} onPreview={async state=>{await load(state.revisionId);}}/>;
  const stateAvailable=forwardOnly&&context.revisionId&&loaded?.setup;
  const stateAction=stateAvailable&&<button type="button" disabled={disabled||dirty||receiverPending||quickForwardPending} onClick={()=>{setStatePage(true);setStatePageDirty(false);setMessage('');setFailure(false);}}>设置状态含义预设</button>;
  const stateDetails=stateAvailable&&<details className="engineering-inline-details" open={statePage} onToggle={event=>{if(event.currentTarget.open!==statePage)setStatePage(event.currentTarget.open);}}><summary onClick={event=>{if(statePage?(statePageDirty||stateSaveUnknown||stateApplyPending||busy):(disabled||dirty||receiverPending||quickForwardPending))event.preventDefault();}}>设置状态含义预设{statePageDirty?' · 有未保存修改':''}{stateSaveUnknown?' · 结果待核查':''}</summary>{stateEditor}</details>;
  const engineeringInspection = scheme==='central'&&loaded?.setup ? <EngineeringInspection key={`${context.actorUserId}:${context.project.projectId}:${loaded.revisionId}`} context={context} loaded={loaded} dirty={dirty} disabled={busy||context.locked||uncertain||cadPending||runtimePending||!loaded.canGenerate} onBusy={setInspectionBusy} onCommitted={async(_task,{recovered=false}={})=>{const info=await client.read(revision.current);if(!current.current)return;setLoaded(info);setInput(editable(info.setup));setPreview(info.generationInputCurrent);if(!forwardOnly)await loadScenes(info.revisionId);const result={revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:info.generationInputCurrent};if(recovered)callbacks.current.onSetupRead?.(result);else callbacks.current.onCommitted?.(result);}}/> : null;
  return <>
    {inlineState&&stateDetails&&createPortal(stateDetails,advancedActionTarget)}
    <div className="project-setup" inert={statePage&&inlineState?true:undefined}>
    <header className="ps-heading" hidden={context.singlePage&&needsDraft}><div>{!context.singlePage&&<div className="ps-eyebrow">工程配置</div>}<div className="ps-title-row"><h1>{forwardOnly?'工程配置':preview?'工程预览':scheme?'配置工程资料':'开始配置当前工程'}</h1></div><p>{forwardOnly?'填写点表与采集地址，按需在下方配置转发目标，点击发布即可自动检查并运行。':preview?'以下画面来自已保存的工程草稿，数值在发布并完成同步后显示。':'先提供点表，系统自动检查并生成基础配置。需要补充的信息会在检查后展开。'}</p></div>
      {project&&<div className="ps-heading-meta"><div className="ps-heading-chips"><span className="ps-project-name" title={project.projectId}>{project.name||project.projectId}</span><span className="ps-tag">{project.activeRevisionId?'已有运行配置':'尚未发布'}</span></div>{forwardOnly&&ready&&!context.loading&&<div className="ps-heading-actions"><button type="button" disabled={quickActionBlocked} onClick={()=>void saveQuickAndContinue({publish:false})}>保存草稿</button><button type="button" className="ps-primary" disabled={quickActionBlocked||context.publicationDenied} onClick={()=>void saveQuickAndContinue()}>{busy?'处理中…':simulationActive?'生成并浏览':'发布'}</button></div>}</div>}</header>
    {forwardOnly&&message&&<p className={failure?'ps-message ps-error':'ps-message'} role={failure?'alert':'status'}>{message}</p>}
    {context.runtimeReference&&<div className="ps-runtime-context" role="status"><strong>来自运行排障：{context.runtimeReference.name||'所选通道'}</strong><p>{runtimeTarget?.status==='found'?'已定位对应采集装置。草稿参数可能与运行版本不同；保存后仍需发布。':context.runtimeReference.destinationId?'已定位转发配置；请在下方展开区核对原目标。':loaded?runtimeTarget?.message:'正在读取对应草稿。'}</p><button type="button" disabled={disabled||dirty} onClick={context.onReturnRuntime}>返回运行排障</button></div>}
    {stateExternalPending&&!statePage&&<p className="ps-message" role="status">本工程有待核查的状态含义写入；请先完成当前编辑，再进入状态含义预设核查。</p>}
    {context.publicationRecovery&&<section className="ps-card ps-publication-recovery" role="status" aria-label="原发布任务状态"><h2>{context.publicationRecovery.phase==='restoring'?'正在读取原发布任务':'原发布任务状态'}</h2><p>{context.publicationRecovery.message}</p>{context.publicationRecovery.publicationId&&<details><summary>任务与版本信息 · {context.publicationRecovery.status}</summary><p>任务：{context.publicationRecovery.publicationId}</p><p>版本：{context.publicationRecovery.revisionId} · 节点：{context.publicationRecovery.nodeId}</p></details>}<button type="button" disabled={context.publicationRecovery.phase==='restoring'||busy||dirty||cadPending||runtimePending||quickForwardPending} onClick={()=>callbacks.current.onPublicationRecovery?.()}>{context.publicationRecovery.nodeOffline?'重新检查节点连接':context.publicationRecovery.phase==='read_denied'?'重新核验发布权限':context.publicationRecovery.phase==='restore_error'?'重新读取原任务':context.publicationRecovery.phase==='review'?'发布':context.publicationRecovery.phase==='pending'?'发布':'查看发布进度'}</button></section>}
    {(forwardOnly&&context.revisionId&&loaded?.setup||ready&&!(context.singlePage&&needsDraft))&&<div className="ps-toolbar ps-main-toolbar" role="group" aria-label="工程配置操作">
      {!inlineState&&stateAction}
      {ready&&!(context.singlePage&&needsDraft)&&<>{context.revisionId&&<button type="button" disabled={disabled||dirty||quickForwardPending||receiverPending} onClick={()=>void load()}>重新读取已保存资料</button>}{!context.singlePage&&!forwardOnly&&<button type="button" disabled={disabled||dirty||quickForwardPending||receiverPending||context.setupNavigationLocked} onClick={()=>callbacks.current.onAdvanced?.('acquisition')}>详细配置</button>}{project.activeRevisionId&&context.onRuntime&&<button type="button" disabled={disabled||dirty||quickForwardPending||receiverPending} onClick={()=>callbacks.current.onRuntime?.()}>{forwardOnly?'查看实时数据':'进入运行监控'}</button>}</>}

    </div>}
    {!ready?<p role="status">{context.loading?'正在读取工程…':context.directoryMessage||'当前没有可配置的工程，请联系管理员分配工程权限。'}</p>:<>
      {context.projects?.length>1&&<label>当前工程<select value={project.projectId} disabled={disabled||dirty||quickForwardPending||receiverPending} onChange={e=>callbacks.current.onProjectChange?.(e.target.value)}>{context.projects.map(p=><option key={p.projectId} value={p.projectId}>{p.name}</option>)}</select></label>}
      {chooseDraft?<div className="ps-card"><h2>继续已保存的编辑版本</h2><p>选择要继续的草稿后，读取其点表与配置资料。</p>{context.drafts.map(draft=><div className="ps-drawing" key={draft.revisionId}><span>编辑版本 {draft.revisionNumber} · {draft.changeNote||draft.revisionId}</span><button type="button" disabled={disabled} onClick={()=>callbacks.current.onSelectDraft?.(draft)}>继续配置</button></div>)}{context.draftMore&&<button type="button" disabled={disabled} onClick={()=>callbacks.current.onMoreDrafts?.()}>加载更早的编辑版本</button>}</div>:needsDraft?<div className="ps-card ps-published-summary"><div className="ps-published-heading"><h2>当前配置</h2><span className="ps-tag">已发布</span></div><PublishedSummary context={context}/><div className="ps-published-actions"><button className="ps-primary" disabled={disabled} onClick={()=>callbacks.current.onStartEditing?.()}>修改工程配置</button>{context.onRuntime&&<button type="button" disabled={disabled} onClick={()=>callbacks.current.onRuntime?.()}>查看实时数据</button>}{context.onPublicationDetails&&<button type="button" onClick={()=>callbacks.current.onPublicationDetails?.()}>{context.publicationDetailsVisible?'收起发布详情':'查看发布详情'}</button>}</div></div>:!scheme?<div className="ps-modes" aria-label="选择业务类型">{modes.filter(([key])=>!business||key===business).map(([key,title,description])=><button key={key} type="button" disabled={disabled} onClick={()=>{setScheme(key);setInput(emptySetup(project.projectId,key));setName(project.name==='默认工程'?'':project.name);}}><span className="ps-mode-icon">{key==='forward'?'⇄':key==='auxiliary'?'▦':'▤'}</span><strong>{title}</strong><span>{description}</span><small>选择并开始配置 →</small></button>)}</div>:preview&&!forwardOnly?<>
        <div className="ps-preview-bar"><div><strong>{loaded?.projectName}</strong><span className="ps-tag">草稿预览 · 待发布</span></div><div><button type="button" disabled={disabled||quickForwardPending} onClick={()=>setPreview(false)}>返回资料配置</button>{scheme==='central'&&context.canOpenForwarding&&<button type="button" disabled={disabled||context.setupNavigationLocked} onClick={()=>callbacks.current.onAdvanced?.('forwarding')}>配置转发映射</button>}{(scheme!=='central'||context.canOpenScreens)&&<button type="button" disabled={disabled||context.setupNavigationLocked} onClick={()=>callbacks.current.onAdvanced?.('screens')}>{scheme==='auxiliary'?'图元画面（备选）':scheme==='central'?'编辑一次接线图':'编辑监视画面'}</button>}<button className="ps-primary" disabled={disabled||quickForwardPending||context.publicationDenied} onClick={requestPublish}>检查并发布</button></div></div>
        {scheme==='central'&&<p className="ps-central-preview-note">请先保存转发映射和画面修改，再检查发布；草稿画面不显示实时数据。</p>}
        <div className="ps-stats">{[['采集通道',loaded?.channelCount],['逻辑点',loaded?.pointCount],...(!forwardOnly?[[scheme==='auxiliary'?'备选图元画面':'监视画面',loaded?.screenCount]]:[])].map(([label,count])=><div key={label}><strong>{count||0}</strong><span>{label}</span></div>)}</div>
        {!forwardOnly&&loaded?.setup?.auxiliaryDraft&&<AuxiliaryRuntime key={JSON.stringify([project.projectId,loaded.revisionId,context.epoch])} context={{projectId:project.projectId,revisionId:loaded.revisionId,csrfToken:context.csrfToken,locked:busy||context.locked||uncertain||cadPending,onSessionExpired:context.onSessionExpired}} state={loaded} onPendingChange={setRuntimePending} onSaved={async info=>{setLoaded(info);setInput(editable(info.setup));setPreview(true);callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:info.generationCurrent});}}/>}
        {!forwardOnly&&pdfStructure&&<div className="ps-toolbar"><button type="button" disabled={disabled||dirty} onClick={()=>void generateLayout()}>从图纸生成轮廓与临时布点</button><small>保留人工位置，生成结果只保存到草稿。</small></div>}{!forwardOnly&&!!loaded?.setup?.drawings.length&&<div className="ps-toolbar"><button type="button" disabled={disabled} aria-pressed={!cadOpen} onClick={()=>setCadOpen(false)}>{pdfStructure?'固定业务页面':'监视画面预览'}</button><button type="button" disabled={disabled} aria-pressed={cadOpen} onClick={()=>setCadOpen(true)}>{pdfStructure?'平面图与点位布置':'CAD 底图与设备定位'}</button></div>}
        {cadOpen&&pdfStructure?<CadEngineeringPanel key={JSON.stringify([loaded.revisionId,placementReference?.screenId])} context={{projectId:project.projectId,revisionId:loaded.revisionId,csrfToken:context.csrfToken,locked:busy||context.locked||uncertain,placement:true,openReference:placementReference,onSessionExpired:context.onSessionExpired}} onPendingChange={setCadPending} onSaved={async()=>{const info=await client.read(revision.current);if(!current.current)return;setLoaded(info);setInput(editable(info.setup));if(!forwardOnly)await loadScenes(info.revisionId);callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:true});}}/>:cadOpen&&loaded?.setup?.drawings.length?<CadEngineeringPanel context={{projectId:project.projectId,revisionId:revision.current,csrfToken:context.csrfToken,locked:busy||context.locked||uncertain,onSessionExpired:context.onSessionExpired}} drawings={loaded.setup.drawings} onPendingChange={setCadPending} onSaved={async()=>{const info=await client.read(revision.current);if(!current.current)return;setLoaded(info);setInput(editable(info.setup));if(!forwardOnly)await loadScenes(info.revisionId);callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:true});}}/>:scheme==='auxiliary'?<AuxiliaryPreview context={{projectId:project.projectId,revisionId:loaded.revisionId,refreshVersion:loaded.revisionRowVersion,onSessionExpired:context.onSessionExpired}} projectName={loaded.projectName} onOpenPlacement={reference=>{setPlacementReference(reference);setCadOpen(true);}}/>:scenes.length>0?<div className="ps-preview"><nav aria-label="生成的监视画面">{scenes.map(s=><button key={s.screenId} aria-current={scene?.screenId===s.screenId?'page':undefined} disabled={busy} onClick={()=>void selectScene(s.screenId)}>{s.name}</button>)}</nav>{scene&&<div className="ps-canvas"><SceneSvg scene={scene}/></div>}</div>:<div className="ps-card"><h2>采集配置已生成</h2><p>可进入详细配置设置转发映射，检查完成后再发布。</p></div>}
      </>:<form onSubmit={check}>
        {business==='central'&&<section className="ps-card ps-central-guide" aria-label="集控工程配置步骤"><h2>配置采集、转发和一次接线图</h2><p>先导入点表并填写采集来源，检查生成工程草稿；然后配置转发映射、编辑一次接线图并绑定点位，最后检查并发布。</p><p>各部分使用当前工程的同一草稿。画面和转发修改需要先保存，发布后才会生效。</p></section>}
        <div className={`ps-card${forwardOnly?" ps-forward-card":""}`}><div className="ps-card-title">{!forwardOnly&&<h2>工程资料</h2>}{!business&&<button type="button" disabled={disabled||!!loaded?.setup||dirty} onClick={()=>setScheme('')}>更换业务类型</button>}</div>
          {!forwardOnly&&<div className="ps-field"><label htmlFor="ps-name">工程名称</label><input id="ps-name" maxLength={128} value={name} required disabled={disabled||!initial} onChange={e=>{setName(e.target.value);setDirty(true);}} placeholder={scheme==='central'?'例如：110kV 城南站集控工程':'例如：110kV 城南站辅控系统'}/><small>{modes.find(m=>m[0]===scheme)?.[1]} · 一个当前工程，按来源添加采集通道。</small></div>}
          {forwardOnly&&plan&&<div className="ps-card" role="status"><strong>点表检查结果{dirty?'（上次检查）':''}</strong><p>已识别：遥信 {plan.candidates.filter(point=>point.type==='single_point'||point.type==='double_point').length}，遥测 {plan.candidates.filter(point=>point.type==='analog').length}，其他 {plan.candidates.filter(point=>!['single_point','double_point','analog'].includes(point.type)).length}。{plan.issueCount?`另有 ${plan.issueCount} 条检查记录需要处理，部分行尚未识别。`:''}</p>{plan.candidates.some(point=>point.unitRecognition==='name_explicit')&&<p>已从点名明确标注自动识别 {plan.candidates.filter(point=>point.unitRecognition==='name_explicit').length} 个单位；请核对，人工修改优先保留。</p>}{plan.candidates.some(point=>point.type==='analog'&&!point.unit)&&<p>其中 {plan.candidates.filter(point=>point.type==='analog'&&!point.unit).length} 个遥测点未填写单位；可在本页点位高级设置中手动或批量设置，不会自动换算数值。</p>}</div>}
          {scheme==='central'&&<p role="note">集控资料可暂存最多 {setupInputLimits(scheme).sources} 台装置、{setupInputLimits(scheme).files} 份点表，原件合计 8 MiB。当前自动组态每次最多 40000 行；较大点表可分批检查和准备；核验后可提交最多10万点草稿；提交后请进入发布，按检查结果确认当前配置是否可用。</p>}
          {forwardOnly?<QuickForwardSetup>{simulationActive&&<p>本机模拟试用：生成时会配置 127.0.0.1:{simulation.remotePort}，索引仅供测试。</p>}{sourceFields}</QuickForwardSetup>:sourceFields}
          {!forwardOnly&&<div className="ps-field"><label htmlFor="ps-cad">CAD 文件 <span>可选</span></label><input id="ps-cad" type="file" multiple accept=".dxf,.dwg" disabled={disabled} onChange={e=>{void addFiles([...e.target.files],undefined,true);e.target.value='';}}/><small>DXF / DWG · 单份 2 MiB，原始文件合计 8 MiB。DWG 由服务器转换，保留原件；生成后配置图层、底图与设备位置。</small>{data.drawings.map((f,j)=><div className="ps-drawing" key={f.fileId}><span>{f.name}{!f.contentBase64&&<a href={'/api/v1/engineering/file?'+new URLSearchParams({projectId:project.projectId,revisionId:revision.current,fileId:f.fileId})}> 下载原图</a>}</span><label className="ps-file-action">替换原图<input type="file" accept=".dxf,.dwg" disabled={disabled} aria-label={`替换原图 ${f.name}`} onChange={e=>{void replaceFile(e.target.files[0],undefined,j,true);e.target.value='';}}/></label><button type="button" disabled={disabled} onClick={()=>{const next=structuredClone(data);next.drawings.splice(j,1);edit(next);}}>移除</button></div>)}</div>}
        </div>
        {forwardOnly&&plan&&<SemanticReview candidates={plan.candidates} stale={dirty}/>}
        {forwardOnly&&loaded?.pointCount>0&&<details className="ps-card ps-inline-points"><summary>查看已保存草稿点表 · {loaded.pointCount} 个点位</summary><QuickForwardBrowse context={{projectId:project.projectId,revisionId:revision.current,epoch:context.epoch}} revisionRowVersion={loaded.revisionRowVersion} sources={loaded.setup.sources} evidence={previewEvidence?.revisionId===revision.current&&previewEvidence?.revisionRowVersion===loaded.revisionRowVersion?previewEvidence:null}/></details>}
        {forwardOnly&&Object.keys(data.resolutions||{}).some(key=>key.startsWith('ioa.'))&&<div className="ps-card"><p>当前资料中有顺序地址变更的确认。如需重新选择，可清除这些确认并重新检查；其他差异处理保留。</p><button type="button" disabled={disabled} onClick={clearAddressConfirmations}>清除顺序地址变更确认并重新检查</button></div>}
        {forwardOnly&&plan&&data.sources.some(source=>source.files.some(file=>file.ioaStart!==undefined))&&<details className="ps-card ps-address-preview"><summary>查看地址检查样例（可选）</summary><p>以下为地址检查样例；发布摘要中可查看完整映射。请核对与实际装置一致。{dirty?'资料已修改，以下为上次检查结果，请重新检查。':''}</p>{plan.ready&&!readyForConfirmation&&<p>尚未取得完整的地址样例，请重新检查；不能生成草稿。</p>}{data.sources.flatMap(source=>source.files.filter(file=>file.ioaStart!==undefined).flatMap(file=>(plan.files.filter(item=>item.fileId===file.fileId).length?plan.files.filter(item=>item.fileId===file.fileId):[null]).map(evidence=>{const rows=evidence?.sampleRows?.filter(row=>Number.isInteger(row.plannedIoa))||[];return <div key={`${file.fileId}-${evidence?.sheetName||''}`}><h3>{source.name} · {file.name}{evidence?.sheetName?` · ${evidence.sheetName}`:''}</h3>{rows.length?<div className="ps-map-table"><table><thead><tr><th>行号</th><th>来源候选 IOA</th>{plan.ready&&<th>生成草稿 IOA</th>}<th>来源</th><th>原始行内容</th></tr></thead><tbody>{rows.map(row=><tr key={row.row}><td>{row.row}</td><td>{row.plannedIoa}</td>{plan.ready&&<td>{row.resultIoa??'未返回'}</td>}<td>{row.ioaSource==='sequence'?'顺序编号':'点表或默认值'}</td><td>{row.cells?.join(' / ')}</td></tr>)}</tbody></table></div>:<p>未返回可展示的地址样例，请重新检查点表。</p>}{Number.isInteger(evidence?.excludedRows)&&evidence.excludedRows>0&&<p>有 {evidence.excludedRows} 行因结束行设置或表尾识别未导入；请核对它们不是需要采集的点。</p>}</div>;})))}</details>}
        {plan?.issues.length>0&&<section className="ps-issues" aria-label="需要补充的配置"><h2>补充这些信息后继续</h2><p>共发现 {plan.issueCount} 条检查记录。同一行可能涉及多项检查，不等于需要逐条修改的点位数量。{plan.issuesTruncated?`以下仅展示 ${plan.issues.length} 条记录；每组数量也仅为当前展示的记录数。`:''}</p>{dirty&&<p>资料已修改，以下仍是上次检查的结果；请重新检查以更新。</p>}{groupPlanIssues(plan.issues).map(({issue,items},n)=>{const source=data.sources.find(s=>s.channelId===issue.channelId),file=source?.files.find(f=>f.fileId===issue.fileId),label=`${source?.name||''}${file?` · ${file.name}`:''}`;return <div key={n}>{items.length===1?<p>{label}{issue.row>0?` · 第 ${issue.row} 行`:''}：{issue.message}</p>:<details><summary>{label}：{issue.message}（{items.length} 条，展开查看行号）</summary><ul>{items.map((item,i)=><li key={i}>{item.row>0?`第 ${item.row} 行`:'未指定行号'}</li>)}</ul></details>}{issueAdvice[issue.code]&&<p className="ps-issue-advice">{issueAdvice[issue.code]}</p>}{source&&<button type="button" onClick={()=>locateSource(source.channelId)}>定位到装置配置</button>}{issue.resolutionKey&&<select aria-label={`处理差异 ${n+1}`} value={data.resolutions[issue.resolutionKey]||''} disabled={disabled} onChange={e=>resolve(issue.resolutionKey,e.target.value)}><option value="">请选择处理方式</option>{issue.code==='SOURCE_REMOVED'?<option value="retain">保留已有配置</option>:issue.code==='STATE_SEMANTICS_REVIEW'?<option value="keep_manual">已核对并保留状态含义</option>:<><option value="keep_manual">保留人工配置</option><option value="use_source">采用此次来源配置</option></>}</select>}</div>;})}{plan.issuesTruncated&&<p>其余问题将在本批修正后继续显示。</p>}</section>}
        {!forwardOnly&&<p className="ps-message">新点位默认开启历史记录：状态、文本变化及质量变化时记录；遥测与累计量每 60 秒在新数据到达时记录。发布后生效，已有人工策略保持不变。详细参数可在本页点位高级设置中调整。</p>}
        {!forwardOnly&&<div className="ps-footer" role="group" aria-label="页面底部操作"><p>保存与生成只修改草稿。发布前可检查连接参数、点位和画面。</p>{scheme==='central'&&<button type="button" disabled={disabled||!name.trim()} onClick={()=>void saveCentralInputs()}>保存资料</button>}<button className="ps-primary" type="submit" disabled={disabled||!data.sources.length||!name.trim()}>{busy?'处理中…':'检查并生成工程'}</button></div>}
      </form>}
    </>}
    {!forwardOnly&&engineeringInspection}
    {message&&!forwardOnly&&<p className={failure?'ps-message ps-error':'ps-message'} role={failure?'alert':'status'}>{message}</p>}
  </div></>;
}
