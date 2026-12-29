import {CancelMaintenanceDialog} from '../../features/points/CancelMaintenanceDialog.jsx';
import {PointFileDialog,FileCheckStatus} from '../../features/project/PointFileDialog.jsx';
import {fileReviewSignature} from '../../features/project/point-file-review.mjs';
import {StationInformationEditor} from '../../features/project/StationInformation.jsx';
import {AuxiliaryBuildPath} from '../../features/auxiliary/engineering/AuxiliaryBuildPath.jsx';
import {createConfigurationWorkflow} from '../../features/project/configuration-lifecycle.mjs';
import {createEngineeringSetupCommands} from '../../features/project/engineering-setup-commands.mjs';
import {randomUuid} from '../../shared/crypto/browser-crypto.mjs';
import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import {PublicationProgress} from '../../features/project/PublicationProgress.jsx';
import {runtimeFocus} from '../../features/forwarding/runtime-focus.mjs';
import React, {useEffect,useMemo,useRef,useState} from 'react';
import {canReviewSavedForwardSetup} from '../../features/project/publication-presentation.mjs';
import {createPortal} from 'react-dom';
import {FileText,Table,Eye,ArrowsClockwise,Trash,PencilSimple,GearSix,ArrowClockwise} from '@phosphor-icons/react';
import {IconButton} from '../../shared/ui/Tooltip.jsx';
import {createSetupClient,emptySetup,newSource,readSetupFile,setupInputLimits,validateSetupFiles} from './../../features/project/setup-client.mjs';
import {applyLocalControlPointStage} from '../../features/points/local-control-point-stage.mjs';
import {publishLocalPointStage} from '../../features/points/local-client.mjs';
import {createLocalForwardSetupClient} from '../../features/project/local-forward-setup-client.mjs';
import {choosePointTableFile,readLocalPointTable,readDraftAcquisitionPointTable,writePointTable} from '../../features/project/local-point-table-export.mjs';
import {createScadaPointClient} from '../../features/points/scada-client.mjs';
import {localForwardRuntimeTitle,localForwardSaveNotice} from '../../features/project/local-forward-status.mjs';
import {beginLocalForwardOperation} from '../../features/project/local-forward-operation.mjs';
import {createScreenClient,createAuxiliaryLocationClient} from '../../features/screens/client.mjs';
import {SceneSvg} from '../../features/screens/SceneSvg.jsx';
import {AuxiliaryPreview} from '../../features/auxiliary/AuxiliaryPreview.jsx';
import {CadEngineeringPanel} from './../../features/screens/engineering/CadEngineeringPanel.jsx';
import {convertDwgFile} from '../../features/screens/cad-conversion-client.mjs';
import {AuxiliaryCreation} from './../../features/auxiliary/engineering/AuxiliaryCreation.jsx';
import {AuxiliaryRuntime} from './../../features/auxiliary/engineering/AuxiliaryRuntime.jsx';
import {QuickForwardSetup} from './QuickForwardSetup.jsx';
import {ProjectRebuildPanel} from './ProjectRebuildPanel.jsx';
import {AcquisitionChannels,AcquisitionChannelActions,AcquisitionChannelDialog} from './AcquisitionChannels.jsx';
import {MmsAcquisitionEditor} from './MmsAcquisitionEditor.jsx';
import {AcquisitionHeader,AcquisitionAdvancedSettings} from './AcquisitionHeader.jsx';
import {McpDraftReview,McpGrantSettings} from './McpDraftReview.jsx';
import {AuxiliaryDrawingImport} from '../../features/auxiliary/engineering/AuxiliaryDrawingImport.jsx';
import {BatchPointImport} from './BatchPointImport.jsx';
import {backupTitle} from './BackupTabs.jsx';
import {ForwardBackupPanel, hasPendingProjectBackup} from './ForwardBackupPanel.jsx';
import {PointFileProgress} from './PointFileProgress.jsx';
import {completeAddressSamples} from './quick-forward-address-review.mjs';
import {ipValid} from '../../shared/validation/host.mjs';
import {IpAddressInput} from '../../shared/ui/IpAddressInput.jsx';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {createPublishedPageClient} from '../../features/project/published-client.mjs';
import {PublishedSummary} from './PublishedSummary.jsx';
import {SemanticReview} from './../../features/point-recognition/SemanticReview.jsx';
import {StateDefaultsPage} from './StateDefaultsPage.jsx';
import {StateDefaultsApply} from './StateDefaultsApply.jsx';
import {ScadaPoints} from '../../features/points/ScadaPoints.jsx';
import {rememberPendingWrite,clearPendingWrite,readPendingWrite,migrateLegacyPending,withPendingWriteLock,stateMappingDigest,unknownWriteStatus} from './../../features/project/pending-write.mjs';
import './project-setup.css';
import '../../shared/ui/point-tree.css';
import '../../shared/ui/controls.css';
const warningSignature=fileReviewSignature;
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
function issueMessage(issue){return issue.message;}
function adviceForIssue(issue){return issueAdvice[issue.code];}
function editable(summary){if(!summary)return null;const {generatedTemplateVersion,...data}=summary;return data;}
const sourceHasPoints=source=>source.protocolId==='iec61850'?!!(source.mms?.reports?.length&&source.mms?.points?.length):!!source.files.length;
function pruneSclOriginals(data){
  if(!data.sclOriginals)return;
  const active=new Set(data.sources.map(s=>s.mms?.sha256));
  data.sclOriginals=Object.fromEntries(Object.entries(data.sclOriginals).filter(([sha])=>active.has(sha)));
  if(!Object.keys(data.sclOriginals).length)delete data.sclOriginals;
}
function newQuickSource(){return {...newSource(),port:2404,commonAddress:1};}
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
  return <><strong>{value?(prefix?`${prefix} · ${value}`:value):prefix}</strong><button type="button" className="ps-rename" disabled={disabled} title="重命名" aria-label={`重命名${label}`} onClick={()=>{setDraft(value||'');setEditing(true);}}><PencilSimple size={14}/></button></>;
}
function PointTableSample({evidence}) {
  if(!evidence?.headers||!evidence?.sampleRows?.length)return null;
  const width=Math.max(evidence.headers.length,...evidence.sampleRows.map(row=>row.cells?.length||0));
  const headers=Array.from({length:Math.min(width,30)},(_,index)=>({index,name:evidence.headers.find(header=>header.index===index)?.name||'（当前表头为空）'}));
  return <div className="ps-map-table"><p>下表显示当前表头及其后的 {evidence.sampleRows.length} 行样例{width>30?'（前 30 列）':''}。如果样例中某行才是列名，请把该行的行号填入“表头行”，再重新检查；例如列名在第 2 行，就填 2。</p><table><thead><tr><th>行号</th>{headers.map(header=><th key={header.index}>{header.index+1}. {header.name}</th>)}</tr></thead><tbody>{evidence.sampleRows.map((row,index)=><tr key={`${row.row}-${index}`}><th scope="row">{row.row}</th>{headers.map(header=><td key={header.index}>{row.cells?.[header.index]??''}</td>)}</tr>)}</tbody></table></div>;
}
export function AutomaticIdentityReview({review,disabled,onConfirm}) {
  const [page,setPage]=useState(0),[checked,setChecked]=useState(()=>new Set());
  const changes=useMemo(()=>[...review.changes].sort((a,b)=>a.sheetName.localeCompare(b.sheetName)||a.row-b.row),[review]);
  const pageSize=100,totalPages=Math.ceil(changes.length/pageSize),visible=changes.slice(page*pageSize,(page+1)*pageSize);
  return <section className="ps-identity-review" aria-label="更换点表的点位核对">
    <h3>核对更换点表的点位</h3>
    <p>共 {review.pointCount} 点，其中 {changes.length} 个名称或单位变化。下表按原工作表和行号列出候选对应，地址和类型一致也不能证明是同一个现场点，请对照装置资料逐项确认。确认后保留原点 ID 和已有画面等关联，并按检查结果更新名称与单位；人工修改可能需要另行确认。</p>
    <div className="ps-identity-review-actions"><button type="button" disabled={disabled||checked.size===totalPages} onClick={()=>setChecked(new Set(Array.from({length:totalPages},(_,index)=>index)))}>全部标记已核对</button><button type="button" disabled={disabled||checked.size!==totalPages} onClick={()=>onConfirm(review.resolutionKey,'use_source')}>确认全部为同一现场点并保留关联</button><span>已核对 {checked.size} / {totalPages} 页</span></div>
    <div className="ps-map-table"><table><thead><tr><th>工作表 / 行</th><th>地址</th><th>原点名 / 单位</th><th>当前点名 / 单位</th><th>新点名 / 单位</th></tr></thead><tbody>{visible.map(change=><tr key={change.pointId}><td>{change.sheetName||'点表'} / {change.row}</td><td>{change.ioa}</td><td>{change.oldName} / {change.oldUnit||'无单位'}</td><td>{change.currentName} / {change.currentUnit||'无单位'}</td><td>{change.newName} / {change.newUnit||'无单位'}</td></tr>)}</tbody></table></div>
    <div className="ps-identity-review-actions"><TablePagination label="更换点表核对分页" itemLabel="项" pageNumber={page+1} pageSize={pageSize} totalCount={changes.length} totalPages={Math.max(1,totalPages)} onPage={value=>setPage((value==='last'?Math.max(1,totalPages):value)-1)}/><button type="button" disabled={disabled||checked.has(page)} onClick={()=>setChecked(previous=>new Set([...previous,page]))}>{checked.has(page)?'本页已核对':'已逐项核对本页'}</button><span>已核对 {checked.size} / {totalPages} 页</span></div>
  </section>;
}
export function ProjectSetup({context}) {
  const business = modes.some(([id])=>id===context.business) ? context.business : '';
  const forwardOnly = business === 'forward';
  const sharedAcquisition = !!business && !context.auxiliarySetup;
  const backupOnly = !!context.backupOnly;
  const [loaded,setLoaded]=useState(null),[input,setInput]=useState(null),[scheme,setScheme]=useState(business),[name,setName]=useState(context.project?.name||'');
  const [working,setBusy]=useState(false),[readingSetup,setReadingSetup]=useState(false);
  const [message,setMessage]=useState(''),[failure,setFailure]=useState(false),[dirty,setDirty]=useState(false),[uncertain,setUncertain]=useState(false);
  const busy=working||readingSetup;
  const [setupReadFailure,setSetupReadFailure]=useState(false);
  const [localRuntime,setLocalRuntime]=useState(null);
  const [configurationRecovery,setConfigurationRecovery]=useState([]),[recoveryError,setRecoveryError]=useState('');
  const [mcpReview,setMcpReview]=useState('');
  const openMcpDraft=context.localForward&&(mcpReview||context.mcpDraft);
  function closeMcpDraft(){setMcpReview('');context.clearMcpDraft?.();}
  const [pipelineProgress,setPipelineProgress]=useState(null);
  const pipelinePublication=useRef(false),publicationChannel=useRef(''),pipelinePhase=useRef('saving');
  function publicationStage(phase,text){pipelinePhase.current=phase;setMessage(text);if(pipelinePublication.current){const value={phase,message:text,canContinue:false};setPipelineProgress(value);callbacks.current.onPublicationProgress?.(value);}}
  const [plan,setPlan]=useState(null),[details,setDetails]=useState(false),[preview,setPreview]=useState(false),[scenes,setScenes]=useState([]),[scene,setScene]=useState(null);
  const [cadOpen,setCadOpen]=useState(false),[cadPending,setCadPending]=useState(false),[runtimePending,setRuntimePending]=useState(false);
  const [placementReference,setPlacementReference]=useState(null);
  const [sclBusy,setSclBusy]=useState(false);
  const mmsPortInput=useRef(null);
  const [pointView,setPointView]=useState(null);
  const [channelEditor,setChannelEditor]=useState(null),[channelError,setChannelError]=useState(''),[channelRemoval,setChannelRemoval]=useState(null);
  const [batchImport,setBatchImport]=useState(false);
  const [backupPending,setBackupPending]=useState(false);
  const [rebuildPending,setRebuildPending]=useState(false);
  const [backupOpen,setBackupOpen]=useState(false);
  const [advancedOpen,setAdvancedOpen]=useState(false);
  const [quickWarnings,setQuickWarnings]=useState([]);
  const [importNotice,setImportNotice]=useState(null),[importEvidence,setImportEvidence]=useState([]),[importWarnings,setImportWarnings]=useState([]),[importSheetOpen,setImportSheetOpen]=useState(()=>new Set());
  const [importProgress,setImportProgress]=useState(null);
  const importWasBusy=useRef(false);
  useEffect(()=>{
    if(importProgress){importWasBusy.current=true;return;}
    if(!importWasBusy.current||importNotice)return;
    importWasBusy.current=false;
    if(!context.visible)return;
    // The original file chooser may have been replaced during import. Native
    // dialog restoration then has no surviving focus target in the editor.
    document.querySelector('.ps-channel-editor')?.closest('dialog[open]')?.querySelector('input:not([type="file"]):not([disabled]),select:not([disabled]),button:not([disabled])')?.focus();
  },[importProgress,importNotice,context.visible]);
  const quickForwardPending=false,receiverPending=false;
  const [statePage,setStatePage]=useState(false),[statePageDirty,setStatePageDirty]=useState(false),[stateSaveUnknown,setStateSaveUnknown]=useState(null),[stateApplyPending,setStateApplyPending]=useState(false),[stateExternalPending,setStateExternalPending]=useState(false),[stateStorageVersion,setStateStorageVersion]=useState(0);
  const [stationEditing,setStationEditing]=useState(false),[stationPending,setStationPending]=useState(false);
  const [buildAdvance,setBuildAdvance]=useState('');
  const [auxiliaryPage,setAuxiliaryPage]=useState(false),[auxiliaryPending,setAuxiliaryPending]=useState(false);
  const [pointPage,setPointPage]=useState(false),[pointEditing,setPointEditing]=useState(false),[pointChannel,setPointChannel]=useState('');
  const [pointKind,setPointKind]=useState('signal');
  const [pointStageDirty,setPointStageDirty]=useState(false),[pointStageVersion,refreshPointStage]=useState(0);
  const [pointReadEpoch,refreshPointRead]=useState(0);
  const [discardLocal,setDiscardLocal]=useState(false);
  const preservePointPageOnExit=useRef(false);
  const pointStage=useRef({candidate:null,original:null,onChange:setPointStageDirty});
  const [controlPointDirty,setControlPointDirty]=useState(false);
  const controlPointStage=useRef({catalog:null,operations:[],onChange:()=>setControlPointDirty(!!controlPointStage.current.operations.length)});
  function clearControlPointStage(){controlPointStage.current.catalog=null;controlPointStage.current.operations=[];setControlPointDirty(false);refreshPointStage(v=>v+1);}

  function clearPointStage(){pointStage.current.candidate=null;pointStage.current.original=null;setPointStageDirty(false);refreshPointStage(v=>v+1);}
  const localEditing=context.localForward&&!context.localReadOnly;

  const [publishedChannels,setPublishedChannels]=useState(null),[publishedChannelRetry,retryPublishedChannels]=useState(0);
  const resumeSetupSection=useRef('');
  const publishedRevision=sharedAcquisition&&context.visible&&!context.backupOnly&&!context.revisionId?context.project?.activeRevisionId:'';
  const publishedPointRevision=pointPage?publishedRevision:'';
  const publishedScope=publishedRevision?`${context.epoch}:${context.project.projectId}:${publishedRevision}`:'';
  const publishedDirectory=publishedScope&&publishedChannels?.scope===publishedScope?publishedChannels:null;
  const pointSources=(publishedRevision?publishedDirectory?.sources:loaded?.setup?.sources)||[];
  const selectedPointChannel=pointSources.some(source=>source.channelId===pointChannel)?pointChannel:(pointSources[0]?.channelId||'');
  const pendingQuickSource=useRef(null);if(!pendingQuickSource.current)pendingQuickSource.current=newQuickSource();
  const sourceRefs=useRef(new Map());
  const callbacks=useRef(context),current=useRef(true),serial=useRef(0),revision=useRef(''),snapshot=useRef(null),inputRef=useRef(null),busyRef=useRef(false);
  const setupRead=useRef(null);
  callbacks.current=context;snapshot.current=loaded;inputRef.current=input;
  useEffect(()=>()=>{current.current=false;serial.current++;setupRead.current?.abort();},[]);
  const client=useMemo(()=>context.project?(context.localForward?createLocalForwardSetupClient({reviewApply:true,csrfToken:context.csrfToken,isCurrent:()=>current.current&&callbacks.current.project?.projectId===context.project.projectId&&callbacks.current.epoch===context.epoch,onRecovery:()=>{if(current.current)setMessage('正在核对本次保存结果，请稍候…');}}):createSetupClient({actorUserId:context.actorUserId,projectId:context.project.projectId,csrfToken:context.csrfToken,isCurrent:()=>current.current&&callbacks.current.project?.projectId===context.project.projectId&&callbacks.current.epoch===context.epoch,onRecovery:()=>{if(pipelinePublication.current)publicationStage(pipelinePhase.current,'服务暂时繁忙，正在自动核验本次配置回执…');}})):null,[context.project?.projectId,context.csrfToken,context.epoch,context.actorUserId,context.localForward]);
  useEffect(()=>{callbacks.current.onPendingChange?.(stationPending||working||dirty||pointStageDirty||controlPointDirty||uncertain||cadPending||runtimePending||quickForwardPending||receiverPending||statePageDirty||!!stateSaveUnknown||stateApplyPending||stateExternalPending||pointEditing||auxiliaryPending||!!channelEditor||!!channelRemoval||batchImport||backupPending||backupOpen||rebuildPending);},[stationPending,working,dirty,pointStageDirty,controlPointDirty,uncertain,cadPending,runtimePending,quickForwardPending,receiverPending,statePageDirty,stateSaveUnknown,stateApplyPending,stateExternalPending,pointEditing,auxiliaryPending,channelEditor,channelRemoval,batchImport,backupPending,backupOpen,rebuildPending]);
  useEffect(()=>{
    const keepPointPage=preservePointPageOnExit.current;preservePointPageOnExit.current=false;
    if(!keepPointPage)setPointPage(false);
    setPointEditing(false);if(!keepPointPage&&resumeSetupSection.current!=='points'){setPointChannel('');setPointKind('signal');}setStatePage(false);setStatePageDirty(false);
    setAuxiliaryPage(false);setChannelEditor(null);setChannelRemoval(null);setBatchImport(false);
  },[context.revisionId,context.project?.projectId,context.epoch]);
  async function load(id=context.revisionId,{preserveMessage=false}={}){
    if(!client||!id||(busyRef.current&&!setupRead.current))return;
    setupRead.current?.abort();
    const read=new AbortController(),token=++serial.current;
    setupRead.current=read;busyRef.current=true;setReadingSetup(true);setSetupReadFailure(false);
    const active=()=>current.current&&token===serial.current;
    try {const result=await client.read(id,read.signal);if(!active())return;
      if(context.buildPath&&!context.backupOnly&&(result.activeRevisionId||!result.setup))
        throw Error('建站草稿已变化，请刷新页面重新读取站点信息。');
      const sameRevision=revision.current===id;revision.current=id;setLoaded(result);setPointView(null);setName(result.projectName);setScheme(result.setup?.scheme||business);setInput(editable(result.setup));setPlan(null);setImportEvidence([]);setImportWarnings(previous=>sameRevision?previous.filter(entry=>result.setup?.sources?.some(source=>source.files.some(file=>file.fileId===entry.fileId&&warningSignature(file)===entry.signature))):[]);setImportNotice(null);setDirty(false);setUncertain(false);setPreview(result.generationInputCurrent??result.generationCurrent);callbacks.current.onSetupRead?.({revisionId:id,generated:result.generationInputCurrent??result.generationCurrent,screenCount:result.screenCount});if(!preserveMessage){setFailure(false);setMessage('');}
      if(!sharedAcquisition&&!forwardOnly&&(!context.buildPath||context.auxiliarySetup)&&(result.generationInputCurrent??result.generationCurrent))await loadScenes(id,read.signal);
      return result;
    }catch(error){if(active()){setSetupReadFailure(true);errorMessage(error);}}finally{if(active()){setupRead.current=null;busyRef.current=false;setReadingSetup(false);}}
  }
  useEffect(()=>{if(context.visible&&context.revisionId&&context.revisionId!==revision.current)void load(context.revisionId);},[context.visible,context.revisionId,client]);
  useEffect(()=>{
    if(!publishedRevision)return;
    const projectId=context.project.projectId,abort=new AbortController();
    const publishedClient=createPublishedPageClient({projectId,revisionId:publishedRevision});
    setPublishedChannels(null);
    async function loadChannels(){
      try {
        const {channels,revisionRowVersion}=await publishedClient.read({limit:1},abort.signal);
        if(abort.signal.aborted)return;
        const setup=await client.read(publishedRevision,abort.signal).catch(error=>{if(error.status===401)throw error;return null;});
        if(abort.signal.aborted)return;
        const setupSources=setup?.activeRevisionId===publishedRevision&&setup.revisionRowVersion===revisionRowVersion?setup.setup?.sources||[]:[];
        const byId=new Map(setupSources.map(source=>[source.channelId,source]));
        const sources=channels.filter(channel=>channel.roleLabel!=='转发').map(channel=>{
          const source=byId.get(channel.id);
          const settings=channel.settings||source;
          return {channelId:channel.id,name:source?.name||channel.id,protocolId:channel.protocol,enabled:channel.enabled,
            remoteAddress:settings?.remoteAddress,port:settings?.port,commonAddress:settings?.commonAddress,
            files:source?.files||[],mms:source?.mms};
        });
        setPublishedChannels({scope:publishedScope,sources});
      } catch(error) {
        if(abort.signal.aborted)return;
        if(error.status===401)callbacks.current.onSessionExpired?.();
        setPublishedChannels({scope:publishedScope,error:error.code==='AUTH_BUSY'
          ?'采集通道读取繁忙，请重新读取。':error.message||'无法读取已发布采集通道。'});
      }
    }
    void loadChannels();
    return ()=>abort.abort();
  },[client,context.project?.projectId,publishedRevision,publishedScope,publishedChannelRetry]);
  async function refreshConfigurationRecovery(){
    if(!client)return;
    try{
      const records=context.localForward?await client.recoverPending():[client.pendingOperation()].filter(Boolean);
      if(!current.current)return;setConfigurationRecovery(records);setRecoveryError('');setUncertain(records.length>0);
    }catch(error){if(current.current){setRecoveryError(error.message);setUncertain(true);}}
  }
  useEffect(()=>{void refreshConfigurationRecovery();const listener=()=>void refreshConfigurationRecovery();window.addEventListener('storage',listener);return()=>window.removeEventListener('storage',listener);},[client,loaded?.revisionRowVersion]);
  async function recoverConfiguration(action,record){
    if(busyRef.current||!client)return;busyRef.current=true;setBusy(true);
    try{
      if(!context.localForward){
        const recovered=await setupCommands().recover();if(recovered){
          const {receipt:result,state:info}=recovered;
          revision.current=info.revisionId;setLoaded(info);setInput(editable(info.setup));setScheme(info.setup.scheme);setDirty(false);
          callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:result.action==='generate'});
          setMessage('原操作回执已核验，已恢复保存的草稿；请核对后继续。');
        }
      }else if(action==='publish'){
        await client.publishDraft(record);const info=await client.read();if(!current.current)return;setLoaded(info);setInput(editable(info.setup));setDirty(false);setMessage('原草稿发布完成，请核对运行状态。');
      }else if(action==='edit'){
        const setup=await client.resumeDraft(record);if(!current.current)return;setInput(editable(setup));setDirty(true);setMessage('已恢复原草稿内容，可以继续编辑后保存。');
      }else if(action==='discard')await client.discardDraft(record);
      await refreshConfigurationRecovery();
      return true;
    }catch(error){errorMessage(error);await refreshConfigurationRecovery();return false;}
    finally{busyRef.current=false;if(current.current)setBusy(false);}
  }
  async function refreshLocalRuntime(){
    if(!context.localForward||!client)return;
    try{const result=await client.status();if(current.current)setLocalRuntime({state:result.runtimeState||'unknown',message:result.detail||'',generation:result.generation});}
    catch(error){if(current.current)setLocalRuntime({state:'unavailable',message:error.message});if(error.status===401)callbacks.current.onSessionExpired?.();}
  }
  useEffect(()=>{if(!context.localForward||!context.visible||!loaded)return;void refreshLocalRuntime();const timer=window.setInterval(()=>void refreshLocalRuntime(),5000);return()=>window.clearInterval(timer);},[context.localForward,context.visible,loaded,client]);
  useEffect(()=>{if(context.localForward||!loaded?.setup||!context.revisionId)return;const suffix=`${context.actorUserId||''}:${context.project?.projectId}:${context.revisionId}`,pointKey=`state-defaults-unknown:${suffix}`,saveKey=`state-defaults-save:${suffix}`;
    function syncPending(){try{const point=readPendingWrite(pointKey),save=readPendingWrite(saveKey);setStateExternalPending(!!point||!!save);setStateSaveUnknown(save);if((point||save)&&!dirty&&!receiverPending&&!statePageDirty&&!pointEditing&&!auxiliaryPending&&!context.locked&&!busy&&!uncertain){setPointPage(false);setAuxiliaryPage(false);setStatePage(true);}}catch{setStateSaveUnknown({corrupt:true});}}
    syncPending();let live=true;void withPendingWriteLock(`state-defaults:${context.project.projectId}:${context.revisionId}`,async()=>{await migrateLegacyPending(saveKey);await migrateLegacyPending(pointKey,async old=>old.stateSemantics?{pointId:old.pointId,oldVersion:old.oldVersion,stateDigest:await stateMappingDigest(old.stateSemantics),saved:old.saved}:old);}).then(()=>{if(live){syncPending();setStateStorageVersion(value=>value+1);}}).catch(()=>{});const listener=event=>{if(event.key===pointKey||event.key===saveKey)syncPending();};window.addEventListener('storage',listener);return()=>{live=false;window.removeEventListener('storage',listener);};
  },[loaded?.setup,context.revisionId,context.project?.projectId,context.actorUserId,dirty,receiverPending,statePageDirty,pointEditing,auxiliaryPending,context.locked,busy,uncertain,context.localForward]);
  const seenExternalVersion=useRef(context.refreshVersion);
  useEffect(()=>{
    if(seenExternalVersion.current===context.refreshVersion||busy||busyRef.current||dirty||receiverPending||uncertain||channelEditor||batchImport||backupPending||backupOpen||statePageDirty||stateSaveUnknown||stateApplyPending||stateExternalPending)return;
    seenExternalVersion.current=context.refreshVersion;
    if(revision.current)void load(revision.current,{preserveMessage:statePage});
  },[context.refreshVersion,busy,dirty,receiverPending,uncertain,channelEditor,batchImport,backupPending,backupOpen,statePageDirty,stateSaveUnknown,stateApplyPending,stateExternalPending,statePage]);
  useEffect(()=>{
    if(context.project?.activeRevisionId&&!context.revisionId&&!busyRef.current&&!dirty&&revision.current){
      revision.current='';setLoaded(null);setInput(null);setScheme(business);setPreview(false);setPlan(null);setMessage('');
    }
  },[context.revisionId,context.project?.activeRevisionId,busy,dirty]);
  useEffect(()=>{if(!loaded&&!dirty)setName(context.project?.name||'');},[context.project?.name,loaded,dirty]);
  function errorMessage(error){if(!current.current)return;setFailure(true);setMessage(error.message||'工程操作未完成，请重新读取。');if(error.operationId){setUncertain(true);void refreshConfigurationRecovery();}if(error.status===401)callbacks.current.onSessionExpired?.();}
  async function exportChannel(source){
    if(dirty||busyRef.current||!loaded?.revisionRowVersion||(!context.localForward&&(!context.revisionId||!(loaded.generationInputCurrent??loaded.generationCurrent))))return;
    busyRef.current=true;setBusy(true);setFailure(false);setMessage('');
    const token=++serial.current,epoch=context.epoch,projectId=context.project?.projectId,revisionId=context.revisionId;
    const isCurrent=()=>current.current&&serial.current===token&&callbacks.current.visible&&callbacks.current.epoch===epoch&&callbacks.current.project?.projectId===projectId&&callbacks.current.revisionId===revisionId;
    try{const handle=await choosePointTableFile('acquisition',source.name);if(!isCurrent())return;setMessage('正在读取已保存的采集点表…');const table=context.localForward?await readLocalPointTable({kind:'acquisition',id:source.channelId,generation:loaded.revisionRowVersion,csrfToken:context.csrfToken,isCurrent}):await readDraftAcquisitionPointTable({source,revisionId,revisionRowVersion:loaded.revisionRowVersion,setupRowVersion:loaded.setupRowVersion,pointClient:createScadaPointClient({projectId,csrfToken:context.csrfToken}),setupClient:client,isCurrent});await writePointTable(handle,table,isCurrent);if(isCurrent())setMessage(context.localForward?'':'已导出保存的草稿点表，按点位 ID 排序。');}
    catch(error){if(isCurrent()){if(error.name==='AbortError')setMessage('');else errorMessage(error);}}
    finally{if(current.current&&serial.current===token){busyRef.current=false;setBusy(false);}}
  }
  function edit(next){pruneSclOriginals(next);if(!busyRef.current){setPipelineProgress(null);callbacks.current.onPublicationProgress?.(null);}setChannelError('');if(next.auxiliaryDraft?.runtime)next.auxiliaryDraft.runtime.confirmed=false;setInput(next);setImportEvidence(previous=>previous.filter(entry=>next.sources.some(source=>source.files.some(file=>file.fileId===entry.fileId&&file.sha256===entry.sourceSha256))));setImportWarnings(previous=>previous.filter(entry=>next.sources.some(source=>source.files.some(file=>file.fileId===entry.fileId&&warningSignature(file)===entry.signature))));setDirty(true);setPreview(false);setFailure(false);setMessage('');}
  function closeAuxiliary(){setAuxiliaryPage(false);setAuxiliaryPending(false);if(revision.current)void load(revision.current);}
  function sourceEdit(index,key,value){const data=structuredClone(inputRef.current||emptySetup(context.project.projectId,scheme));if(sharedAcquisition&&!data.sources[index]&&index===0)data.sources.push(structuredClone(pendingQuickSource.current));data.sources[index][key]=value;edit(data);}
  function fileEdit(index,fileIndex,key,value){const data=structuredClone(inputRef.current),file=data.sources[index].files[fileIndex];const changedStructure=(key==='sheetName'||key==='headerRow')&&file[key]!==value;const changed=JSON.stringify(file[key])!==JSON.stringify(value);const cleared=changed?clearSequentialResolutions(data):0;file[key]=value;if(changedStructure){setImportWarnings(previous=>previous.filter(entry=>entry.fileId!==file.fileId));file.mapping={};if(key==='headerRow')delete file.sheetReviews;if(key==='sheetName')delete file.dataEndRow;setPlan(previous=>previous&&({...previous,files:previous.files.map(entry=>entry.fileId===file.fileId?{...entry,headers:[],sampleRows:[]}:entry)}));setImportEvidence(previous=>previous.map(entry=>entry.fileId===file.fileId?{...entry,headers:[],sampleRows:[]}:entry));}edit(data);if(cleared)setMessage('点表设置已更改，之前的顺序地址变更确认已清除；请重新检查并核对。');else if(changedStructure)setMessage(key==='sheetName'?'工作表已更改，字段映射和结束行已清除；请复核编号及默认值后重新检查。':'表头已更改，字段映射已清除；请复核结束行、编号及默认值后重新检查。');if(changed&&(key==='sheetReviews'||sharedAcquisition&&(key==='sheetName'||key==='autoRecognize')))void recheckSelectedSheet(data,file);}
  const cadReadOptions=()=>({convertDwg:file=>convertDwgFile({projectId:context.project.projectId,csrfToken:context.csrfToken,isCurrent:()=>current.current&&callbacks.current.epoch===context.epoch},file)});
  function importError(error,names){
    if(error.status===401){callbacks.current.onSessionExpired?.();return;}
    setImportNotice({title:'点表检查未完成',names,issues:[{message:error.status===0?'点表检查未完成，请检查网络后重新选择文件。':error.message||'无法读取点表，请检查文件后重新选择。'}],issueCount:1});
  }
  function revealCentralAdvanced(channelId){if(sharedAcquisition&&!channelEditor){const index=inputRef.current?.sources.findIndex(source=>source.channelId===channelId);if(index>=0)editChannel(index);}requestAnimationFrame(()=>{const advanced=sharedAcquisition?document.querySelector('.ps-channel-editor .ps-central-advanced'):sourceRefs.current.get(channelId)?.querySelector('.ps-central-advanced');if(advanced)advanced.open=true;});}
  async function checkImportedFiles(data,uploads,isCurrent,showSuccess=false,commitFiles){
    const issues=[],evidence=[],warnings=[];let issueCount=0,requiresSourceFix=false;
    for(const file of uploads){
      const source=data.sources.find(source=>source.files.some(item=>item.fileId===file.fileId));
      if(!isCurrent())return;
      setImportProgress({phase:'checking',name:file.name,index:uploads.indexOf(file)+1,total:uploads.length});
      const result=await client.checkPointFile({channelId:source.channelId,file});
      if(!isCurrent())return;
      requiresSourceFix ||= result.issues.some(issue=>['POINT_NUMBER_SEQUENCE_GAP','POINT_NUMBER_INVALID','AUTO_ORDINAL_INVALID'].includes(issue.code));
      evidence.push(...result.files.map(entry=>({...entry,sourceSha256:file.sha256,sourceSettingsSignature:fileReviewSignature(file)})));issueCount+=result.issueCount;
      for(const issue of result.issues)if(issues.length<20)issues.push({...issue,name:file.name});warnings.push({fileId:file.fileId,sha256:file.sha256,signature:warningSignature(file),items:result.warnings||[],issues:result.issues,issueCount:result.issueCount});
    }
    if(!isCurrent())return;
    if(requiresSourceFix){
      setImportNotice({title:'点表检查未通过',names:uploads.map(file=>file.name),issues,issueCount,requiresSourceFix:true});
      return false;
    }
    commitFiles?.();
    setImportEvidence(previous=>[...previous.filter(item=>!uploads.some(file=>file.fileId===item.fileId)),...evidence]);
    setImportWarnings(previous=>[...previous.filter(item=>!uploads.some(file=>file.fileId===item.fileId)),...warnings]);
    const needSheets=issues.filter(issue=>issue.code==='SHEET_REQUIRED').map(issue=>issue.fileId);
    if(needSheets.length&&!pointView){setImportSheetOpen(previous=>new Set([...previous,...needSheets]));if(sharedAcquisition){const issueSource=data.sources.find(source=>source.files.some(file=>needSheets.includes(file.fileId)));if(issueSource)revealCentralAdvanced(issueSource.channelId);}}
    if(issueCount&&!pointView)setImportNotice({title:'点表检查未通过',names:uploads.map(file=>file.name),issues,issueCount});
    else if(showSuccess&&!issueCount&&!warnings.some(entry=>entry.items.length))setMessage('所选工作表内容检查通过；工程生成和发布仍需检查。');
    return true;
  }
  async function recheckSelectedSheet(data,file){
    if(busyRef.current)return;busyRef.current=true;setBusy(true);setImportNotice(null);
    const epoch=context.epoch,projectId=context.project.projectId;const active=()=>current.current&&callbacks.current.epoch===epoch&&callbacks.current.project?.projectId===projectId&&callbacks.current.visible;
    try{await checkImportedFiles(data,[file],active,true);}catch(error){if(active())importError(error,[file.name]);}finally{busyRef.current=false;if(current.current){setBusy(false);setImportProgress(null);}}
  }
  async function addFiles(files,index,drawing=false){
    if(!files.length||busyRef.current)return;busyRef.current=true;setBusy(true);
    const epoch=context.epoch,projectId=context.project.projectId;const active=()=>current.current&&callbacks.current.epoch===epoch&&callbacks.current.project?.projectId===projectId&&callbacks.current.visible;
    setImportNotice(null);
    if(sharedAcquisition&&!drawing)setImportProgress({phase:'reading',name:files[0].name,index:1,total:files.length});
    try{let data=structuredClone(inputRef.current||emptySetup(context.project.projectId,scheme));
      const uploads=[];for(const file of files){if(sharedAcquisition&&!drawing)setImportProgress({phase:'reading',name:file.name,index:uploads.length+1,total:files.length});if(drawing&&/\.dwg$/i.test(file.name))setMessage('正在转换并检查 DWG 原图…');const upload=await readSetupFile(file,drawing,cadReadOptions());uploads.push(sharedAcquisition&&!drawing?{...upload,ioaStart:1,autoRecognize:true}:upload);}
      if(!active())return;
      if(sharedAcquisition&&index!==undefined){
        const existing=data.sources[index]?.files?.length||0;
        if(forwardOnly&&existing+uploads.length>1)throw Error('一个采集装置只能使用一个点表；请为其他点表添加采集通道。');
      }
      if(drawing){if(data.drawings.length+uploads.length>8)throw Error('最多上传 8 份 CAD 文件。');data.drawings.push(...uploads);}
      else if(index===undefined){for(const f of uploads){const source=sharedAcquisition?newQuickSource():newSource();source.name=f.name.replace(/\.[^.]*$/,'');source.stationName=data.stationInfo?.name||'';source.files=[f];data.sources.push(source);}}
      else {if(sharedAcquisition&&!data.sources[index]&&index===0)data.sources.push(structuredClone(pendingQuickSource.current));const source=data.sources[index];if(sharedAcquisition&&!source.files.length&&source.name==='采集通道'&&uploads.length)source.name=uploads[0].name.replace(/\.[^.]*$/,'');source.files.push(...uploads);}
      validateSetupFiles(data);
      const commit=()=>{const cleared=!drawing&&uploads.length?clearSequentialResolutions(data):0;edit(data);if(cleared)setMessage('点表已添加，之前的顺序地址变更确认已清除；请重新检查并核对。');};
      if(sharedAcquisition&&!drawing)await checkImportedFiles(data,uploads,active,false,commit);else commit();
    }catch(error){if(active()){if(sharedAcquisition&&!drawing)importError(error,[...files].map(file=>file.name));else errorMessage(error);}}finally{busyRef.current=false;if(current.current){setBusy(false);setImportProgress(null);}}
  }
  async function replaceFile(file,index,j,drawing=false){
    if(!file||busyRef.current)return;busyRef.current=true;setBusy(true);
    const epoch=context.epoch,projectId=context.project.projectId;const active=()=>current.current&&callbacks.current.epoch===epoch&&callbacks.current.project?.projectId===projectId&&callbacks.current.visible;
    setImportNotice(null);
    if(sharedAcquisition&&!drawing)setImportProgress({phase:'reading',name:file.name,index:1,total:1});
    try{if(drawing&&/\.dwg$/i.test(file.name))setMessage('正在转换并检查 DWG 原图…');const next=await readSetupFile(file,drawing,cadReadOptions());if(!active())return;const data=structuredClone(inputRef.current);const files=drawing?data.drawings:data.sources[index].files;const prior=files[j],sameFile=next.sha256===prior.sha256&&next.format===prior.format;const addressRule=!drawing&&sharedAcquisition&&(prior.ioaStart!==undefined||!sameFile)?{ioaStart:prior.ioaStart??1}:{};const rowRange=sameFile&&prior.dataEndRow!==undefined?{dataEndRow:prior.dataEndRow}:{};files[j]=sameFile||drawing?{...next,...addressRule,...rowRange,...(!drawing&&sharedAcquisition?{autoRecognize:prior.autoRecognize??true}:{}),...(sameFile&&prior.sheetReviews?{sheetReviews:prior.sheetReviews}:{}),fileId:prior.fileId,mapping:prior.mapping,defaults:prior.defaults,sheetName:prior.sheetName,headerRow:prior.headerRow}:{...next,...addressRule,...(sharedAcquisition?{autoRecognize:true}:{}),fileId:prior.fileId,defaults:prior.defaults};validateSetupFiles(data);
      const commit=()=>{const cleared=!drawing&&!sameFile?clearSequentialResolutions(data):0;edit(data);if(!drawing&&!sameFile){setPlan(null);setMessage(cleared?'点表已替换，顺序地址变更确认、工作表和字段映射已清除；请重新检查并核对。':'点表已替换，工作表和字段映射已重置；请核对编号、行顺序和默认值后重新检查。');}};
      if(sharedAcquisition&&!drawing)await checkImportedFiles(data,[files[j]],active,false,commit);else commit();}
    catch(error){if(active()){if(sharedAcquisition&&!drawing)importError(error,[file.name]);else errorMessage(error);}}finally{busyRef.current=false;if(current.current){setBusy(false);setImportProgress(null);}}
  }
  function removeSource(index){if(!inputRef.current?.sources?.[index])return;const data=structuredClone(inputRef.current);data.sources.splice(index,1);const cleared=clearSequentialResolutions(data);if(!data.sources.length)pendingQuickSource.current=newQuickSource();edit(data);if(cleared)setMessage('装置已移除，之前的顺序地址变更确认已清除；请重新检查并核对。');}
  function channelSnapshot(){return {input:inputRef.current,dirty,preview,plan,details,message,failure,importEvidence,importWarnings,importNotice,importSheetOpen};}
  function editChannel(index){if(disabled||channelEditor)return;publicationChannel.current=inputRef.current.sources[index].channelId;setChannelError('');setChannelEditor({channelId:inputRef.current.sources[index].channelId,creating:false,snapshot:channelSnapshot()});}
  function addSource(){
    if(disabled||channelEditor)return;
    const data=structuredClone(inputRef.current||emptySetup(context.project.projectId,scheme));
    if(data.sources.length>=setupInputLimits(scheme).sources)return;
    const source=newQuickSource();source.stationName=data.stationInfo?.name||'';publicationChannel.current=source.channelId;data.sources.push(source);
    setChannelEditor({channelId:source.channelId,creating:true,snapshot:channelSnapshot()});setChannelError('');edit(data);
  }
  function cancelChannel(){
    if(busy||!channelEditor)return;
    const prior=channelEditor.snapshot;inputRef.current=prior.input;setInput(prior.input);setDirty(prior.dirty);setPreview(prior.preview);setPlan(prior.plan);setDetails(prior.details);setMessage(prior.message);setFailure(prior.failure);setImportEvidence(prior.importEvidence);setImportWarnings(prior.importWarnings);setImportNotice(prior.importNotice);setImportSheetOpen(prior.importSheetOpen);setChannelEditor(null);setChannelError('');
  }
  function applyChannel(){
    if(disabled||!channelEditor)return;
    const data=structuredClone(inputRef.current),source=data.sources.find(source=>source.channelId===channelEditor.channelId);
    let error='';
    if(!sourceHasPoints(source))error=source.protocolId==='iec61850'?'请选择模型、报告和测点。':'请选择点表文件。';
    else if(!ipValid(source.remoteAddress))error='请填写有效的装置 IP 地址。';
    else if(!['iec104','iec61850'].includes(source.protocolId))error='请选择 IEC 104 或 IEC 61850 MMS 采集协议。';
    else if(source.protocolId==='iec61850'&&(!Number.isInteger(source.port)||source.port<1||source.port>65535)){
      error='MMS 端口须为 1 到 65535 的整数。';
      const panel=mmsPortInput.current?.closest('details');
      if(panel){panel.open=true;mmsPortInput.current.focus();}
    }
    else if(!Number.isInteger(source.port)||source.port<0||source.port>65535||!Number.isInteger(source.commonAddress)||source.commonAddress<0||source.commonAddress>65535)error='端口和公共地址须为 0 到 65535 的整数。';
    if(error){setChannelError(error);return;}
    source.name=source.name.trim()||source.mms?.ied||source.files[0].name.replace(/\.[^.]*$/,'');source.remoteAddress=source.remoteAddress.trim();
    const unchanged=JSON.stringify(data)===JSON.stringify(channelEditor.snapshot.input);
    if(unchanged){cancelChannel();return;}
    edit(data);setChannelEditor(null);setChannelError('');
  }
  function removeFile(index,j){const data=structuredClone(inputRef.current);data.sources[index].files.splice(j,1);const cleared=clearSequentialResolutions(data);edit(data);if(cleared)setMessage('点表已移除，之前的顺序地址变更确认已清除；请重新检查并核对。');}
  const setupCommands=()=>createEngineeringSetupCommands({client,isCurrent:()=>current.current&&callbacks.current.epoch===context.epoch&&callbacks.current.project?.projectId===context.project.projectId&&callbacks.current.actorUserId===context.actorUserId});
  async function initializeAndSave({quickDefaults=false}={}){
    let info=snapshot.current;let id=revision.current||context.revisionId;
    const project=context.project;
    if(!id||(!info?.setup&&project.status==='pending_activation'&&!project.activeRevisionId)){
      id=id||'draft-'+randomUuid();
      revision.current=id;
      ({state:info}=await setupCommands().initialize({revisionId:id,expectedProjectRowVersion:info?.projectRowVersion||project.rowVersion,name:name.trim()||project.name,scheme}));setLoaded(info);
    }else if(!info){info=await client.read(id);setLoaded(info);}
    const data=structuredClone(inputRef.current||emptySetup(project.projectId,scheme));data.scheme=scheme;
    if(data.stationInfo)for(const source of data.sources)if(!source.stationName)source.stationName=data.stationInfo.name;
    if(quickDefaults)for(const source of data.sources){source.remoteAddress=source.remoteAddress.trim();for(const file of source.files){if(file.ioaStart===undefined)file.ioaStart=1;if(file.autoRecognize===undefined)file.autoRecognize=true;}}
    const {receipt:saved,state:result}=await setupCommands().save(info,data);snapshot.current=result;inputRef.current=editable(result.setup);setLoaded(result);setInput(inputRef.current);setDirty(false);
    callbacks.current.onCommitted?.({revisionId:id,projectName:result.projectName,revisionRowVersion:saved.revisionRowVersion,generated:false});
    if(context.buildPath)callbacks.current.onSetupRead?.({revisionId:id,generated:result.generationInputCurrent??result.generationCurrent});
    return {revisionId:id,expectedRevisionRowVersion:saved.revisionRowVersion,expectedSetupRowVersion:saved.setupRowVersion};
  }
  function stationInfoSaved(info){
    setStationEditing(false);setStationPending(false);setLoaded(info);
    snapshot.current=info;inputRef.current=editable(info.setup);setInput(inputRef.current);
    setMessage('站点信息已保存。');
    callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:false});
    if(context.buildPath)callbacks.current.onSetupRead?.({revisionId:info.revisionId,generated:info.generationInputCurrent??info.generationCurrent});
  }
  async function prepareLegacyForwardRestore(){
    if(!client||busyRef.current||dirty||context.revisionId||context.project?.activeRevisionId)return;
    busyRef.current=true;setBusy(true);setMessage('');
    try{const id='draft-'+randomUuid();revision.current=id;const {receipt:result,state:info}=await setupCommands().initialize({revisionId:id,expectedProjectRowVersion:context.project.rowVersion,name:name.trim()||context.project.name,scheme:business});
      setLoaded(info);setInput(editable(info.setup));setScheme(business);
      callbacks.current.onCommitted?.({revisionId:id,projectName:info.projectName,revisionRowVersion:result.revisionRowVersion,generated:false});setFailure(false);setMessage('');
    }catch(error){errorMessage(error);}finally{busyRef.current=false;if(current.current)setBusy(false);}
  }
  async function generate(fields,result,stage,{loadPreview=true,verifyCurrent=false}={}){
    publicationStage('generating',forwardOnly?'正在生成采集通道和逻辑点…':'正在生成通道、逻辑点、设备和画面…');
    const {state:info}=await setupCommands().generate(fields,result,stage);
    if(verifyCurrent&&!(info.generationInputCurrent??info.generationCurrent)){
      setLoaded(info);callbacks.current.onSetupRead?.({revisionId:info.revisionId,generated:false});
      throw Error('当前输入的生成结果尚待核对，请重新读取草稿。');
    }
    setLoaded(info);setInput(editable(info.setup));setDirty(false);setPlan(null);setFailure(false);setPreview(true);setCadOpen(info.setup.scheme!=='central'&&info.setup.drawings.length>0);setMessage(forwardOnly?'工程草稿已生成。发布后开始采集并按已配置的转发目标发送数据。':'工程草稿已生成。');
    callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:true});
    if(!forwardOnly&&loadPreview)await loadScenes(info.revisionId);
    else if(!loadPreview){setScenes([]);setScene(null);}
    return info;
  }
  async function completeQuickPlan(fields,result,publish,{loadPreview=!publish,verifyCurrent=false}={}){
    const generated=await generate(fields,result,undefined,{loadPreview,verifyCurrent});if(!current.current)return '';
    callbacks.current.onCommitted?.({revisionId:fields.revisionId,projectName:callbacks.current.project?.name,revisionRowVersion:generated.revisionRowVersion,generated:true,
      associationNotes:(result.warnings||[]).filter(w=>['AUXILIARY_CONTROL_MATCH','AUXILIARY_CONTROL_REVIEW','CONTROL_NOTES_REVIEW','CONTROL_IMPORT_RESTRICTED','CONTROL_SHEET_REVIEW'].includes(w.code)).sort((a,b)=>Number(b.code==='AUXILIARY_CONTROL_MATCH')-Number(a.code==='AUXILIARY_CONTROL_MATCH')).map(w=>w.message),
      reviewNotes:[...(generated.setup?.historyAutoCleanupEnabled?[`历史保存 ${generated.setup.historyRetentionDays??1095} 天，发布后自动永久删除超过期限的采集和计算历史。`]:[]),...(result.warnings||[]).map(item=>item.message),...(result.files||[]).filter(file=>file.excludedRows>0).map(file=>`${file.sheetName||'点表'}有 ${file.excludedRows} 行因结束行设置或表尾识别未导入，请核对。`)]});
    if(publish)publicationStage('preparing','采集配置已生成，正在准备发布…');else setMessage('采集草稿已保存，发布后生效。');
    return publish?fields.revisionId:'';
  }
  async function applyStagedControlPoints(){
    if(!localEditing||busyRef.current||pointEditing||uncertain||context.publicationDenied||!controlPointDirty)return;
    const release=beginLocalForwardOperation();
    busyRef.current=true;setBusy(true);setFailure(false);setMessage('');
    try{
      const modeChanged=controlPointStage.current.operations.some(op=>op.action==='channelMode');
      await applyLocalControlPointStage(context.csrfToken,controlPointStage.current);
      if(!current.current)return;
      clearControlPointStage();
      setMessage(modeChanged?'采集通道执行方式已保存，未下发命令。现有控制运行实例需要经授权重新加载。':'采集侧遥控遥调点已保存，可在转发点维护中选择。未下发命令。');
    }catch(error){
      if(!current.current)return;
      if(error.unknown)clearControlPointStage();
      else if(error.status===409)refreshPointStage(v=>v+1);
      errorMessage(error);
    }finally{release();busyRef.current=false;if(current.current)setBusy(false);}
  }
  async function applyStagedPoints(){
    if(!localEditing||busyRef.current||pointEditing||uncertain||context.publicationDenied||!pointStageDirty)return;
    const release=beginLocalForwardOperation();
    busyRef.current=true;setBusy(true);setFailure(false);
    callbacks.current.onPendingChange?.(true);
    try {
      const receipt=await publishLocalPointStage({csrfToken:context.csrfToken,pointStage});
      clearPointStage();
      const info=await client.read();
      if(!current.current)return;
      setLoaded(info);setInput(editable(info.setup));
      setMessage(receipt.runtimeState==='running'?'采集点配置已保存并生效。':receipt.runtimeState==='starting'?'采集点配置已保存，正在启动。':'采集点配置已保存，请核对运行状态。');
      callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:true});
      void refreshLocalRuntime();
    }catch(error){
      if(!current.current)return;
      if(error.name==='AbortError')return;
      if(error.saved||error.unknown){clearPointStage();setUncertain(true);void refreshConfigurationRecovery();}
      errorMessage(error);
    }finally{release();busyRef.current=false;if(current.current)setBusy(false);}
  }
  async function saveQuickAndContinue({publish=true,continueBuild=false}={}){
    if(!client||!sharedAcquisition||busyRef.current||uncertain||channelEditor||channelRemoval||batchImport||backupPending||backupOpen||(context.localForward&&(!dirty||!localEditing))||(publish&&callbacks.current.publicationDenied))return;
    if(context.localForward){
      const releaseOperation=beginLocalForwardOperation();
      busyRef.current=true;setBusy(true);setFailure(false);setMessage('正在保存并生效…');
      let confirmedReceipt=null;
      try {
        const workflow=createConfigurationWorkflow({
          isCurrent:()=>current.current&&callbacks.current.epoch===context.epoch&&callbacks.current.project?.projectId===context.project.projectId,
          saveDraft:setup=>client.saveDraft(setup),publishDraft:draft=>client.publishDraft(draft),
        });
        const {publication:receipt}=await workflow.run(structuredClone(inputRef.current));
        confirmedReceipt=receipt;
        const info=await client.read();if(!current.current)return;
        setLoaded(info);setInput(editable(info.setup));setDirty(false);setFailure(receipt.runtimeState==='degraded');
        setMessage(receipt.runtimeState==='running'?'配置已保存并生效。':receipt.runtimeState==='degraded'?'配置已保存并生效，运行状态降级，请查看通道状态。':receipt.runtimeState==='starting'?'配置已保存，正在启动。':'配置已保存，运行状态待核验。');
        void refreshLocalRuntime();
        callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:true});
      } catch(error){
        if(confirmedReceipt && error.status!==401 && error.status!==403){
          if(current.current){setFailure(true);setSetupReadFailure(true);setUncertain(true);setMessage('配置已保存，但当前配置读取暂不可用，请读取当前配置和运行状态后再操作。');}
        }else if(error.name==='AbortError'){
          if(current.current)setMessage('本次未生效，修改仍保留。');
        }else if(error.reimportReport){
          setPlan({...error.reimportReport,localReimport:true,inputSignature:JSON.stringify({...inputRef.current,resolutions:{}})});setDetails(true);errorMessage(error);
        }else if(error.saved){
          try{const info=await client.read();if(current.current){setLoaded(info);setInput(editable(info.setup));setDirty(false);}}catch{if(current.current)setSetupReadFailure(true);}
          if(current.current){setFailure(true);setMessage(error.unknown?'配置已保存，运行状态待核验。':`配置已保存、未运行：${error.message}`);}
        }else if(error.unknown){if(current.current){setFailure(true);setUncertain(true);setMessage(error.message);}}
        else errorMessage(error);
      }finally{
        releaseOperation();void refreshConfigurationRecovery();busyRef.current=false;
        if(current.current)setBusy(false);
      }
      return;
    }
    if(publish&&canReviewSavedForwardSetup({loaded:snapshot.current,revisionId:context.revisionId,dirty,receiverPending,uncertain,pending:cadPending||runtimePending||quickForwardPending||statePageDirty||stateSaveUnknown||stateApplyPending||stateExternalPending,forwardingRequired:false})){
      pipelinePublication.current=true;publicationStage('preparing','正在核对本次发布配置…');
      const source=(inputRef.current?.sources||[]).find(item=>item.channelId===(pointChannel||publicationChannel.current))||(inputRef.current?.sources||[]).at(-1);
      callbacks.current.onGenerateAndRun?.(context.revisionId,{channelId:source?.channelId,nodeId:source?.nodeId});pipelinePublication.current=false;return;
    }
    const sources=inputRef.current?.sources||[];
    if(!sources.length||sources.some(source=>!sourceHasPoints(source))){setFailure(true);setMessage('请为每个采集装置选择点表。');return;}
    if(forwardOnly&&sources.some(source=>source.files.length>1)){setFailure(true);setMessage('一个采集装置只能使用一个点表；请移除多余点表或为其他点表添加采集通道。');return;}
    const invalidStart=sources.find(source=>source.files.some(file=>file.ioaStart!==undefined&&(!Number.isInteger(file.ioaStart)||file.ioaStart<1||file.ioaStart>16777215)));
    if(invalidStart){if(sharedAcquisition){revealCentralAdvanced(invalidStart.channelId);setImportSheetOpen(previous=>new Set([...previous,...invalidStart.files.map(file=>file.fileId)]));}setFailure(true);setMessage('信息体起始地址须为 1 到 16777215 的整数。');return;}
    const invalidEnd=sources.find(source=>source.files.some(file=>file.dataEndRow!==undefined&&(!Number.isInteger(file.dataEndRow)||file.dataEndRow<=file.headerRow||file.dataEndRow>11000)));
    if(invalidEnd){if(sharedAcquisition){revealCentralAdvanced(invalidEnd.channelId);setImportSheetOpen(previous=>new Set([...previous,...invalidEnd.files.map(file=>file.fileId)]));}setFailure(true);setMessage(business==='central'?'已有数据结束行须在表头行之后，且不超过 11000；请调整表头行，或更换点表文件。':'数据结束行须在表头行之后，且不超过 11000。');return;}
    if(sources.some(source=>{const address=source.remoteAddress.trim();return !ipValid(address);})){setFailure(true);setMessage('请填写有效的装置 IP 地址。');return;}
    busyRef.current=true;setBusy(true);setFailure(false);pipelinePublication.current=publish;publicationStage('saving','正在保存点表和装置地址…');
    const workflow=createConfigurationWorkflow({
      isCurrent:()=>current.current&&callbacks.current.epoch===context.epoch&&callbacks.current.project?.projectId===context.project.projectId,
      saveDraft:()=>initializeAndSave({quickDefaults:true}),
      prepareDraft:async fields=>{
        publicationStage('checking','正在检查点表和采集地址…');const automaticPlan=publish&&!inputRef.current?.auxiliaryDraft;if(automaticPlan)setPlan(null);const result=await client.plan(automaticPlan?{...fields,detail:'automatic'}:fields);if(!current.current)return {ready:false};setPlan(result.planDetail==='automatic'?null:result);
        const excludedWarnings=(result.files||[]).filter(file=>Number.isInteger(file.excludedRows)&&file.excludedRows>0).map(file=>{
          const source=inputRef.current?.sources?.find(item=>item.channelId===file.channelId);
          const inputFile=source?.files?.find(item=>item.fileId===file.fileId);
          const label=[inputFile?.name||'点表',file.sheetName].filter(Boolean).join(' · ');
          return {message:`${label}有 ${file.excludedRows} 行因结束行设置或表尾识别未导入，请核对是否需要采集。`};
        });
        setQuickWarnings([...(result.warnings||[]),...excludedWarnings]);
        if(!result.ready){if(sharedAcquisition){const firstIssue=(result.issues||[]).find(issue=>issue.channelId||issue.fileId);const issueSource=sources.find(source=>source.channelId===firstIssue?.channelId||source.files.some(file=>file.fileId===firstIssue?.fileId));if(issueSource)revealCentralAdvanced(issueSource.channelId);}setDetails(true);setFailure(true);setMessage((result.issues||[]).some(issue=>issue.code==='ROW_LIMIT')?`采集资料已保存；点表数据行总数超过 ${scheme==='central'?100000:scheme==='forward'?200000:40000} 行，请减少数据后重试，本次未生成或发布。`:`点表和地址已保存，但有 ${result.issueCount} 项需要核对，尚未生成采集点。`);return {ready:false};}
        if(inputRef.current?.auxiliaryDraft&&result.generationKind!=='auxiliary_runtime'){
          setFailure(true);setMessage('采集资料已保存；请在辅控组态中核对设备结构和采集映射，再发布。');return {ready:false};
        }
        if(!inputRef.current?.auxiliaryDraft&&!completeAddressSamples(result,inputRef.current))throw Error('未取得完整的地址样例，请重新检查点表；尚未生成或发布。');
        await completeQuickPlan(fields,result,publish,{loadPreview:!publish&&!continueBuild,verifyCurrent:continueBuild});
        return {ready:true,draft:{revisionId:fields.revisionId}};
      },
      publishDraft:draft=>{
        if(callbacks.current.publicationDenied)throw Object.assign(Error('当前无发布权限，请核对授权。'),{status:403});
        if(typeof callbacks.current.onGenerateAndRun!=='function')throw Error('发布入口暂不可用，请重新读取工程。');
        callbacks.current.onPendingChange?.(false);
        const source=(inputRef.current?.sources||[]).find(item=>item.channelId===(pointChannel||publicationChannel.current))||(inputRef.current?.sources||[]).at(-1);
        callbacks.current.onGenerateAndRun?.(draft.revisionId,{channelId:source?.channelId,nodeId:source?.nodeId});
        // The controller owns the persisted single-node/partition task and its
        // runtime verification. Starting it is never a completion receipt.
        return {state:'pending',revisionId:draft.revisionId};
      },
    });
    let publicationStarted=false;
    try{
      const result=await workflow.run(undefined,{publish});publicationStarted=!!result.publication;
      if(continueBuild&&result.prepared.ready)setBuildAdvance(result.prepared.draft.revisionId);
    }
    catch(error){errorMessage(error);}finally{if(current.current){busyRef.current=false;setBusy(false);if(!publicationStarted&&pipelinePublication.current){setPipelineProgress(null);callbacks.current.onPublicationProgress?.(null);}pipelinePublication.current=false;}}
  }
  async function check(event){event?.preventDefault();if(sharedAcquisition){await saveQuickAndContinue({publish:false});return;}if(!client||!scheme||busyRef.current||uncertain||(business&&scheme!==business))return;
    busyRef.current=true;setBusy(true);setFailure(false);setMessage('正在保存资料并检查点表…');
    try{const fields=await initializeAndSave();const result=await client.plan(fields);if(!current.current)return;setPlan(result);
      if(result.ready)await generate(fields,result);else{setDetails(true);setFailure(true);setMessage(`有 ${result.issueCount} 项需要补充，已定位到相关来源。资料已保存，可稍后继续。`);}}
    catch(error){errorMessage(error);}finally{if(current.current){busyRef.current=false;setBusy(false);}}
  }
  async function loadScenes(id=revision.current,signal){
    const sc=(business==='auxiliary'?createAuxiliaryLocationClient:createScreenClient)({projectId:context.project.projectId,revisionId:id});const result=await sc.list(false,signal);if(!current.current||signal?.aborted)return;setScenes(result.screens);
    if(result.screens.length){const first=await sc.get(result.screens[0].screenId,false,signal);if(current.current&&!signal?.aborted)setScene(first.scene);}
  }
  async function selectScene(id){if(busyRef.current)return;busyRef.current=true;setBusy(true);try{const result=await createScreenClient({projectId:context.project.projectId,revisionId:revision.current}).get(id,false);if(current.current)setScene(result.scene);}catch(error){errorMessage(error);}finally{busyRef.current=false;setBusy(false);}}
  async function generateLayout(){if(!client||busyRef.current||dirty||uncertain)return;busyRef.current=true;setBusy(true);setFailure(false);setMessage('正在从图纸提取建筑轮廓并生成临时设备位置…');try{
    const state=await client.read(revision.current),fields={revisionId:state.revisionId,expectedRevisionRowVersion:state.revisionRowVersion,expectedSetupRowVersion:state.setupRowVersion};
    const result=await client.plan({...fields,stage:'layout'});if(!result.ready)throw Error(result.issues.map(issue=>issue.message).slice(0,3).join('；'));
    await generate(fields,result,'layout');setPlacementReference(null);setCadOpen(true);setMessage('轮廓平面与临时布点已保存到草稿；待定位设备可直接拖动调整。');
  }catch(error){errorMessage(error);}finally{busyRef.current=false;if(current.current)setBusy(false);}}
  function resolve(key,value){const data=structuredClone(inputRef.current);if(value==='')delete data.resolutions[key];else data.resolutions[key]=value;edit(data);}
  function clearAddressConfirmations(){if(disabled||!inputRef.current)return;const data=structuredClone(inputRef.current);if(!clearSequentialResolutions(data))return;inputRef.current=data;edit(data);void check();}
  function requestPublish(){const source=(inputRef.current?.sources||[]).find(item=>item.channelId===(pointPage?selectedPointChannel:(pointChannel||publicationChannel.current)))||(inputRef.current?.sources||[]).at(-1);callbacks.current.onPublish?.({channelId:source?.channelId,nodeId:source?.nodeId});}
  function locateSource(channelId){if(sharedAcquisition){revealCentralAdvanced(channelId);return;}setDetails(true);requestAnimationFrame(()=>{const node=sourceRefs.current.get(channelId);node?.scrollIntoView({block:'start',behavior:'smooth'});node?.focus({preventScroll:true});});}
  const project=context.project,ready=!!project&&!context.loading;
  const initial=project?.status==='pending_activation'&&!project?.activeRevisionId&&!loaded?.setup;
  const data=input||emptySetup(project?.projectId||'',scheme);
  const readyForConfirmation=completeAddressSamples(plan,data);
  const displayedSources=data.sources;
  const buildDraftPending=context.buildPath&&sharedAcquisition&&!backupOnly&&(!context.revisionId||loaded?.revisionId!==context.revisionId);
  const disabled=buildDraftPending||busy||context.locked||uncertain||cadPending||runtimePending||auxiliaryPending||backupPending||backupOpen||rebuildPending;
  const quickActionBlocked=!!channelEditor||!!channelRemoval||batchImport||disabled||pointEditing||(!context.localForward&&!data.sources.length)||data.sources.some(source=>!sourceHasPoints(source));
  const pdfStructure=!!loaded?.setup?.auxiliaryDraft&&loaded.setup.drawings.some(f=>f.format==='pdf');
  const needsDraft=project?.activeRevisionId&&!context.revisionId;
  const waitingForDraft=sharedAcquisition&&!context.localForward&&!context.revisionId&&!needsDraft;
  useEffect(()=>{
    if(!context.visible||!buildDraftPending||!waitingForDraft||context.loading||context.locked
        ||context.directoryReadFailed||context.buildDraftError||uncertain||dirty)return;
    callbacks.current.onReadBuildDraft?.();
  },[context.visible,context.epoch,project?.projectId,buildDraftPending,waitingForDraft,context.loading,
      context.locked,context.directoryReadFailed,context.buildDraftError,uncertain,dirty]);
  useEffect(()=>{
    const section=resumeSetupSection.current;
    if(!section||!context.visible||context.loading||disabled||!context.revisionId||loaded?.revisionId!==context.revisionId)return;
    resumeSetupSection.current='';
    if(section==='points'){setPointPage(true);return;}
    if(!loaded.setup){setMessage('当前编辑版本缺少采集配置资料。');setFailure(true);return;}
    if(section==='station')setStationEditing(true);
    if(section==='states')setStatePage(true);
    if(section==='history')setAdvancedOpen(true);
  },[context.visible,context.loading,context.revisionId,disabled,loaded]);
  const runtimeTarget=context.runtimeReference&&!context.runtimeReference.destinationId?runtimeFocus(context.runtimeReference,{projectId:context.project?.projectId,activeRevisionId:context.project?.activeRevisionId,channels:data.sources}):null;
  useEffect(()=>{
    if(runtimeTarget?.status!=='found'||busy||!context.visible)return;
    const element=sourceRefs.current.get(context.runtimeReference.channelId);
    if(element){element.scrollIntoView({block:'center',behavior:'auto'});element.focus({preventScroll:true});}
  },[context.runtimeReference?.nonce,loaded?.revisionId,busy,context.visible]);
  const renderSheetSettings=(source,index)=>source.files.map((f,j)=>{const spreadsheet=['xls','xlsx'].includes(f.format);const evidence=importEvidence.find(e=>e.fileId===f.fileId)||plan?.files.find(e=>e.fileId===f.fileId);const SheetTag=sharedAcquisition?'div':'details';return <SheetTag className="ps-quick-sheet" key={f.fileId} {...(sharedAcquisition?{}:{open:importSheetOpen.has(f.fileId)||details&&plan?.issues.some(issue=>issue.fileId===f.fileId)||undefined})}>{!sharedAcquisition&&<summary>{source.files.length>1?`${f.name} · `:''}点表高级设置（可选）</summary>}
              <strong>{f.name}</strong><div className="ps-grid">{spreadsheet&&<label>工作表{evidence?.sheets?.length?<select aria-label={`${f.name} 工作表`} value={f.sheetName} disabled={disabled} onChange={e=>fileEdit(index,j,'sheetName',e.target.value)}><option value="">{f.autoRecognize!==false?'自动识别工作表':evidence.sheets.length===1?`自动选择唯一工作表：${evidence.sheets[0].name}`:'请选择工作表'}</option>{f.sheetName&&!evidence.sheets.some(s=>s.name===f.sheetName)&&<option value={f.sheetName}>{f.sheetName}（未找到）</option>}{evidence.sheets.map(s=><option key={s.name} value={s.name}>{s.name}</option>)}</select>:<input aria-label={`${f.name} 工作表`} value={f.sheetName} disabled={disabled} placeholder="检查后显示可选工作表" onChange={e=>fileEdit(index,j,'sheetName',e.target.value)}/>}</label>}<label>表头行<input aria-label={`${f.name} 表头行`} type="number" min="1" max="1000" value={f.headerRow} disabled={disabled} onChange={e=>fileEdit(index,j,'headerRow',Number(e.target.value))}/></label><label>数据结束行（可选）<input aria-label={`${f.name} 数据结束行`} type="number" min={f.headerRow+1} max="11000" value={f.dataEndRow??''} disabled={disabled} placeholder="留空则读取到表尾" onChange={e=>fileEdit(index,j,'dataEndRow',e.target.value===''?undefined:Number(e.target.value))}/></label>{sharedAcquisition||f.ioaStart!==undefined?<label>信息体起始地址<input aria-label={`${f.name} 信息体起始地址`} type="number" min="1" max="16777215" step="1" required={f.ioaStart!==undefined} placeholder={f.ioaStart===undefined?'未启用顺序编号':undefined} value={f.ioaStart??''} disabled={disabled} onChange={e=>fileEdit(index,j,'ioaStart',e.target.value===''?'':Number(e.target.value))}/></label>:<div><span>旧点表未启用顺序编号</span><button type="button" disabled={disabled} onClick={()=>fileEdit(index,j,'ioaStart',1)}>启用从 1 顺序编号</button></div>}</div>
              {!sharedAcquisition&&spreadsheet&&<small>{f.autoRecognize===false?'明确选择工作表和表头行；只处理选中的一张工作表。':'自动识别遥信、遥测工作表；选择特定工作表时仅处理所选表。'}</small>}
              <label><input type="checkbox" checked={f.autoRecognize===false} disabled={disabled} onChange={e=>fileEdit(index,j,'autoRecognize',!e.target.checked)}/>使用明确的表头和工作表</label>
            </SheetTag>;});
  const renderSourceMapping=(source,index)=><>{(!forwardOnly||source.files.length>0||details&&plan?.issues.some(issue=>issue.channelId===source.channelId))&&<details open={details&&plan?.issues.some(issue=>issue.channelId===source.channelId)||undefined}><summary>字段映射与默认值{details&&plan?.issues.some(issue=>issue.channelId===source.channelId)?' · 请补充检查提示中的项目':''}</summary><fieldset disabled={disabled}>{!sharedAcquisition&&<p>此处明确填写的连接参数优先于点表；留空则从点表读取。</p>}{<div className="ps-grid">
              {!sharedAcquisition&&<><label>通道名称<input maxLength={128} value={source.name} onChange={e=>sourceEdit(index,'name',e.target.value)}/></label><label>厂家 / 来源<input maxLength={128} value={source.vendor} onChange={e=>sourceEdit(index,'vendor',e.target.value)}/></label></>}
              {!sharedAcquisition&&<label>采集协议<select value={source.protocolId} onChange={e=>sourceEdit(index,'protocolId',e.target.value)}><option value="iec104">IEC 60870-5-104</option><option value="iec61850">IEC 61850（自动生成待支持）</option><option value="modbus-tcp">Modbus TCP（自动生成待支持）</option><option value="other">其他（手工配置）</option></select></label>}
              <label>采集节点<select value={source.nodeId} onChange={e=>sourceEdit(index,'nodeId',e.target.value)}><option value="">从点表读取 / 唯一节点自动匹配</option>{loaded?.nodeIds.map(n=><option key={n} value={n}>{n}</option>)}</select></label>
              {!sharedAcquisition&&<><label>装置 IP 地址<IpAddressInput value={source.remoteAddress} placeholder="从点表读取或在此填写" onChange={value=>sourceEdit(index,'remoteAddress',value)}/></label>
              <label>端口<input type="number" min="0" max="65535" value={source.port||''} placeholder="例如 2404" onChange={e=>sourceEdit(index,'port',Number(e.target.value))}/></label>
              <label>公共地址<input type="number" min="0" max="65535" value={source.commonAddress||''} placeholder="例如 1" onChange={e=>sourceEdit(index,'commonAddress',Number(e.target.value))}/></label></>}
              <label>装置时区<input value={source.stationTimeZone} maxLength={128} placeholder="例如 Asia/Shanghai" onChange={e=>sourceEdit(index,'stationTimeZone',e.target.value)}/></label>
              {!forwardOnly&&<><label>默认设备编码<input value={source.equipmentCode} maxLength={128} placeholder="点表没有设备列时填写" onChange={e=>sourceEdit(index,'equipmentCode',e.target.value)}/></label><label>默认设备名称<input value={source.equipmentName} maxLength={128} onChange={e=>sourceEdit(index,'equipmentName',e.target.value)}/></label>
              <label>默认设备类别<select value={source.category} onChange={e=>sourceEdit(index,'category',e.target.value)}>{categories.filter(([key])=>!forwardOnly||key==='general'||key===source.category).map(([key,label])=><option key={key} value={key}>{label}</option>)}</select></label><label>站点编码<input maxLength={128} value={source.stationCode} onChange={e=>sourceEdit(index,'stationCode',e.target.value)}/></label><label>站点名称<input maxLength={128} value={source.stationName} onChange={e=>sourceEdit(index,'stationName',e.target.value)}/></label></>}
            </div>}{source.files.map((f,j)=>{const evidence=plan?.files.find(e=>e.fileId===f.fileId)||importEvidence.find(e=>e.fileId===f.fileId);const fileHasIssue=details&&plan?.issues.some(issue=>issue.fileId===f.fileId);return <details key={f.fileId} className="ps-mapping" open={fileHasIssue||undefined}><summary>{f.name}{forwardOnly?'':' · 字段映射与默认值'}{fileHasIssue?' · 请核对':''}</summary>{(!forwardOnly||!['xls','xlsx'].includes(f.format))&&<div className="ps-grid"><label>表头行<input type="number" min="1" max="1000" value={f.headerRow} onChange={e=>fileEdit(index,j,'headerRow',Number(e.target.value))}/></label>{['xls','xlsx'].includes(f.format)&&<label>工作表名称{evidence?.sheets?.length?<select value={f.sheetName} onChange={e=>fileEdit(index,j,'sheetName',e.target.value)}><option value="">{f.autoRecognize!==false?'自动识别工作表':evidence.sheets.length===1?`自动选择唯一工作表：${evidence.sheets[0].name}`:'请选择工作表'}</option>{f.sheetName&&!evidence.sheets.some(s=>s.name===f.sheetName)&&<option value={f.sheetName}>{f.sheetName}（未找到）</option>}{evidence.sheets.map(s=><option key={s.name} value={s.name}>{s.name}</option>)}</select>:<input value={f.sheetName} placeholder="检查后可选择工作表" onChange={e=>fileEdit(index,j,'sheetName',e.target.value)}/>}</label>}</div>}{!forwardOnly&&evidence?.sheets?.length>1&&<p>{f.autoRecognize===false?'明确选择工作表时只处理所选表。':'自动识别遥信、遥测工作表；选择特定工作表时仅处理所选表。'}</p>}{!sharedAcquisition&&<PointTableSample evidence={evidence}/>}<div className="ps-map-table"><table><thead><tr><th>字段</th><th>点表列（留空为自动识别）</th><th>缺省值（点表未提供时使用）</th></tr></thead><tbody>{Object.entries(columns).map(([key,label])=><tr key={key}><th scope="row">{label}</th><td><select aria-label={`${label}列`} value={f.mapping[key]??''} onChange={e=>{const mapping={...f.mapping};if(e.target.value==='')delete mapping[key];else mapping[key]=Number(e.target.value);fileEdit(index,j,'mapping',mapping);}}><option value="">自动识别</option><option value="-1">忽略点表列，使用默认值</option>{evidence?.headers?.map(h=><option key={h.index} value={h.index}>{h.index+1}. {h.name}</option>)}</select></td><td><input aria-label={`${label}默认值`} maxLength={256} value={f.defaults[key]||''} onChange={e=>fileEdit(index,j,'defaults',{...f.defaults,[key]:e.target.value})}/></td></tr>)}</tbody></table></div></details>;})}</fieldset></details>}</>;
  const renderProtocolSelector=(source,index)=>sharedAcquisition&&<label>采集协议<select className="ps-channel-protocol" value={source.protocolId} disabled={disabled||sclBusy||!channelEditor?.creating||!!source.files.length||!!source.mms?.sha256} onChange={e=>{
    const next=structuredClone(inputRef.current);const c=next.sources[index];c.protocolId=e.target.value;c.port=c.protocolId==='iec104'?2404:102;c.commonAddress=c.protocolId==='iec104'?1:0;delete c.mms;edit(next);
  }}><option value="iec104">IEC 104</option><option value="iec61850">IEC 61850 MMS</option></select></label>;
  function viewFile(source,file,initialTab,opener){
    setPointView({channelId:source.channelId,fileId:file.fileId,sha256:file.sha256,initialTab,opener});
  }
  function closePointFile(){
    const opener=pointView.opener;
    setPointView(null);
    requestAnimationFrame(()=>(opener?.closest('.pf-attachment,.pf-list-file')?.querySelector('.pf-view')||opener)?.focus({preventScroll:true}));
  }
  const viewSourceIndex=pointView?data.sources.findIndex(s=>s.channelId===pointView.channelId):-1;
  const viewSource=data.sources[viewSourceIndex];
  const viewFileIndex=viewSource?.files.findIndex(f=>f.fileId===pointView.fileId&&f.sha256===pointView.sha256)??-1;
  const viewed=viewSource?.files[viewFileIndex];
  const reportFor=file=>importWarnings.find(r=>r.fileId===file.fileId&&r.signature===warningSignature(file));
  const renderChannelFields=(source,index)=>sharedAcquisition&&source.protocolId==='iec61850'?<>
    {renderProtocolSelector(source,index)}
    <label>装置 IP 地址<IpAddressInput value={source.remoteAddress} placeholder="例如 192.168.1.10" disabled={disabled} onChange={v=>sourceEdit(index,'remoteAddress',v)}/></label>
    {loaded?.nodeIds?.length>1&&<label>采集节点<select value={source.nodeId} onChange={e=>sourceEdit(index,'nodeId',e.target.value)}><option value="">请选择节点</option>{loaded.nodeIds.map(n=><option key={n}>{n}</option>)}</select></label>}
    <MmsAcquisitionEditor key={source.channelId} client={client} revisionId={context.revisionId||''} source={source} original={data.sclOriginals?.[source.mms?.sha256]} disabled={disabled} onBusy={setSclBusy}
      onChange={(resource,selection)=>{const next=structuredClone(inputRef.current);const c=next.sources.find(s=>s.channelId===source.channelId);if(!c)return;
        next.sclOriginals={...next.sclOriginals,[resource.sha256]:resource};c.mms={...selection,sha256:resource.sha256};
        if(c.name==='采集通道'&&selection.ied)c.name=selection.ied;edit(next);}}>
      <label>通道名称<input value={source.name} maxLength={128} disabled={disabled} onChange={e=>sourceEdit(index,'name',e.target.value)} placeholder="自动使用 IED 名称"/></label>
      <label>MMS 端口<input ref={mmsPortInput} type="number" min="1" max="65535" value={source.port||''} disabled={disabled} onChange={e=>sourceEdit(index,'port',Number(e.target.value))}/></label>
    </MmsAcquisitionEditor>
  </>:<>{renderProtocolSelector(source,index)}{!sharedAcquisition&&<div className="ps-source-title"><InlineName value={source.name} prefix={`装置 ${index+1}`} label={`装置 ${index+1}`} disabled={disabled} onCommit={value=>sourceEdit(index,'name',value)}/><span>{source.files.length} 份点表</span>{!sharedAcquisition&&!!data.sources[index]&&<button type="button" disabled={disabled} onClick={()=>removeSource(index)}>移除来源</button>}{sharedAcquisition&&!!data.sources[index]&&<button type="button" disabled={disabled} onClick={()=>removeSource(index)}>移除采集通道</button>}</div>}
            <div className={sharedAcquisition?"quick-setup-row":"ps-source-files"}>{sharedAcquisition&&<div className="quick-setup-row-title"><span className="quick-setup-icon quick-setup-icon-file"><FileText size={25}/></span><div><h3>点表文件</h3>{!sharedAcquisition&&<p>选择对应装置点表，后续核对地址和类型。</p>}</div></div>}<div className={sharedAcquisition?"quick-setup-row-content ps-file-field":"ps-source-files-content"}>
            {sharedAcquisition&&<span className="ps-file-label">点表文件</span>}<div className="ps-files">{source.files.map((f,j)=><div key={f.fileId} className="pf-attachment">
              <Table size={30} weight="duotone" aria-hidden="true"/>
              <div className="pf-file-meta">
                <strong title={f.name}>{f.name}</strong>
                {f.contentBase64&&<FileCheckStatus report={reportFor(f)} disabled={disabled} onView={(tab,opener)=>viewFile(source,f,tab,opener)}/>}
              </div>
              <div className="pf-file-actions">
                {f.contentBase64&&<button className="pf-view" type="button" disabled={disabled} onClick={e=>viewFile(source,f,'preview',e.currentTarget)}>
                  <Eye size={16} aria-hidden="true"/>查看</button>}
                <label className="ps-file-action"><ArrowsClockwise size={16} aria-hidden="true"/>替换<input aria-label={`替换 ${f.name}`} type="file" accept=".csv,.tsv,.xls,.xlsx,.txt" disabled={disabled} onChange={e=>{void replaceFile(e.target.files[0],index,j);e.target.value='';}}/></label>
                <button type="button" className="ps-remove-file" disabled={disabled} onClick={()=>{
              if(sharedAcquisition)setChannelEditor(editor=>editor&&{...editor,removeFileId:f.fileId});
              else removeFile(index,j);
            }}>
                  <Trash size={16} aria-hidden="true"/>移除</button>
              </div>
            </div>)}</div>

            {sharedAcquisition&&!source.files.length&&<span className="ps-central-file-prompt"><FileText size={17} aria-hidden="true"/>请选择点表文件</span>}
            {(!sharedAcquisition||!source.files.length)&&<label className="ps-file-action">{sharedAcquisition?'选择文件':source.files.length?'＋ 为此装置追加点表':'选择该装置的点表'}<input aria-label={`装置 ${index+1} 的点表`} type="file" multiple={!sharedAcquisition} accept=".csv,.tsv,.xls,.xlsx,.txt" disabled={disabled} onChange={e=>{void addFiles([...e.target.files],index);e.target.value='';}}/></label>}

            </div></div>
            {sharedAcquisition&&<><label className="ps-channel-ip-label">装置 IP 地址<IpAddressInput autoFocus aria-label={`${source.name}装置 IP 地址`} value={source.remoteAddress} placeholder="例如 192.168.1.10" disabled={disabled} onChange={value=>{setChannelError('');sourceEdit(index,'remoteAddress',value);}}/></label><p className="ps-channel-protocol-note">IEC 104 · 端口 {source.port||'从点表读取'} · 公共地址 {source.commonAddress||'从点表读取'}</p></>}

{sharedAcquisition&&<details className="ps-central-advanced" open={source.files.some(file=>importSheetOpen.has(file.fileId))||details&&plan?.issues.some(issue=>issue.channelId===source.channelId||source.files.some(file=>file.fileId===issue.fileId))||undefined}>
  <summary>高级设置</summary>
  <div className="ps-central-advanced-content"><label>通道名称<input maxLength={128} value={source.name} disabled={disabled} onChange={event=>sourceEdit(index,'name',event.target.value)} placeholder="自动使用文件名"/></label><section className="ps-central-advanced-section" aria-label="点表设置"><h4>点表设置</h4>
    {source.files.length?renderSheetSettings(source,index):<div className="ps-quick-sheet" title="请先选择点表文件"><div className="ps-grid"><label>表头行<input aria-label="选择点表后设置表头行" type="number" value="1" disabled readOnly/></label><label>信息体起始地址<input aria-label="选择点表后设置信息体起始地址" type="number" value="1" disabled readOnly/></label></div></div>}
  </section>
  <section className="ps-central-advanced-section" aria-label="协议设置"><h4>协议设置</h4><div className="ps-central-protocol-fields">
    <label>端口<input aria-label={`${source.name}端口`} type="number" min="0" max="65535" value={source.port||''} placeholder="例如 2404" disabled={disabled} onChange={event=>sourceEdit(index,'port',Number(event.target.value))}/></label>
    <label>公共地址<input aria-label={`${source.name}公共地址`} type="number" min="0" max="65535" value={source.commonAddress||''} placeholder="例如 1" disabled={disabled} onChange={event=>sourceEdit(index,'commonAddress',Number(event.target.value))}/></label>
  </div></section><div className="ps-central-advanced-mapping">{renderSourceMapping(source,index)}</div></div>
</details>}
{!sharedAcquisition&&renderSourceMapping(source,index)}
          </>;
  const legacySourceFields=<>
    <div className="ps-field"><label htmlFor="ps-files">点表文件 <span className="ps-required">必填</span></label><div className="ps-upload"><strong>选择一个或多个点表</strong><p>首次批量选择的每个文件各建一条采集通道；同一装置的分表可在通道内追加。</p><input id="ps-files" type="file" multiple accept=".csv,.tsv,.xls,.xlsx,.txt" disabled={disabled} onChange={event=>{void addFiles([...event.target.files]);event.target.value='';}}/></div></div>
    {displayedSources.map((source,index)=><section className="ps-source" key={source.channelId} ref={node=>{if(node)sourceRefs.current.set(source.channelId,node);else sourceRefs.current.delete(source.channelId);}} tabIndex={-1} aria-label={`采集来源 ${index+1}`}>{renderChannelFields(source,index)}</section>)}
  </>;
  const editingChannelIndex=channelEditor?data.sources.findIndex(source=>source.channelId===channelEditor.channelId):-1;
  const removingFileIndex=channelEditor?.removeFileId
    ? data.sources[editingChannelIndex]?.files.findIndex(f=>f.fileId===channelEditor.removeFileId)??-1 : -1;
  const keepChannelFile=()=>setChannelEditor(editor=>editor&&{...editor,removeFileId:null});
  const supportsProjectBackup=business==='forward'||business==='auxiliary';
  useEffect(()=>{
    const revisionId=business==='auxiliary'?(project?.activeRevisionId||''):context.revisionId;
    if(backupOnly||!context.visible||context.localForward||!supportsProjectBackup||!project||(business!=='auxiliary'&&!revisionId))return;
    if(hasPendingProjectBackup({projectId:project.projectId,revisionId,actorId:context.actorUserId,auxiliary:business==='auxiliary'}))
      callbacks.current.onRecoverBackup?.();
  },[backupOnly,business,context.visible,context.localForward,context.revisionId,context.actorUserId,project?.projectId,project?.activeRevisionId,supportsProjectBackup]);
  async function finishBackupImport(receipt,confirmation) {
    const restored=business==='auxiliary';
    const info=await load(restored?receipt.revisionId:context.revisionId,{preserveMessage:true});
    if(confirmation){
      const latest=callbacks.current;
      if(!current.current||!latest.visible||!latest.backupOnly||latest.epoch!==context.epoch||latest.project?.projectId!==receipt.projectId)
        throw Error('当前工程已切换，请查询原还原操作。');
      if(!info)throw Error('备份已导入，暂时无法读取配置。请查询原操作以继续生效。');
      if(info.revisionId!==receipt.revisionId||info.revisionRowVersion!==receipt.revisionRowVersion
        ||(info.activeRevisionId||'')!==confirmation.baseRevisionId||(latest.project.activeRevisionId||'')!==confirmation.baseRevisionId)
        throw Object.assign(Error('还原版本或工程生效版本已变化，请重新预览并确认。'),{restoreSuperseded:true});
    }
    callbacks.current.onCommitted?.({
      revisionId:context.localForward?info?.revisionId:receipt.revisionId,
      projectName:info?.projectName||project.name,
      revisionRowVersion:context.localForward?info?.revisionRowVersion:receipt.revisionRowVersion,
      generated:context.localForward||!!(info?.generationInputCurrent??info?.generationCurrent),
      forwardingSaved:true,restoredFromBackup:restored,
    });
    setFailure(!info);
    if(restored) setMessage(info?'':'配置已还原，请重新读取工程。');
    else if(context.localForward) setMessage(info?(receipt.cleared?'配置已清空，请核对运行状态。':'已恢复配置，请核对运行状态。'):'配置已提交，但读取失败，请重新读取。');
    else setMessage(info?'':'导入已提交，但配置读取失败，请重新读取后检查。');
  }
  const backupControlsBusy=busy||context.locked||cadPending||runtimePending||auxiliaryPending||quickForwardPending||receiverPending
    ||!!channelEditor||!!channelRemoval||batchImport||statePageDirty||pointEditing||rebuildPending||(backupOnly&&setupReadFailure);
  const localDraftsReadyForRebuild=context.localForward&&!recoveryError&&configurationRecovery.length>0
    &&configurationRecovery.every(draft=>['draft','failed'].includes(draft.state)&&!draft.replacementPending&&!draft.dispatchUncertain);
  const backupNotices=backupOnly&&<>
    {ready&&context.projects?.length>1&&<label>当前工程<select value={project.projectId} disabled={disabled||dirty} onChange={event=>context.onProjectChange?.(event.target.value)}>{context.projects.map(item=><option key={item.projectId} value={item.projectId}>{item.name}</option>)}</select></label>}
    {message&&(!context.localForward||setupReadFailure)&&<p className={failure?'ps-backup-notice is-error':'ps-backup-notice'} role={failure?'alert':'status'}>{message}</p>}
    {setupReadFailure&&<button type="button" className="eg-button" disabled={busy||context.locked} onClick={()=>void load()}>重新读取工程</button>}
  </>;
  const localSettings=context.localForward&&<McpGrantSettings csrfToken={context.csrfToken} onSessionExpired={context.onSessionExpired}/>;
  const backupControl=ready&&(context.localForward||(backupOnly&&supportsProjectBackup))&&<ForwardBackupPanel
    key={JSON.stringify([project.projectId,business==='auxiliary'?project.activeRevisionId:context.revisionId,context.actorUserId,context.epoch])}
    auxiliary={business==='auxiliary'} localForward={context.localForward} backupOnly={backupOnly} localSettings={localSettings}
    projectId={project.projectId} revisionId={context.revisionId||''} publishedRevisionId={project.activeRevisionId||''} actorId={context.actorUserId}
    csrfToken={context.csrfToken} expectedGeneration={loaded?.revisionRowVersion} disabled={backupControlsBusy||uncertain}
    rebuildDisabled={backupControlsBusy||(uncertain&&!localDraftsReadyForRebuild)} dirty={dirty||pointStageDirty}
    onPendingChange={setBackupPending} onOpenChange={setBackupOpen}
    notice={backupNotices} rebuildPending={rebuildPending}
    rebuild={backupOnly&&business==='auxiliary'&&<ProjectRebuildPanel key={`${project.projectId}:${context.actorUserId}`}
      project={project} actorId={context.actorUserId} csrfToken={context.csrfToken}
      disabled={disabled||dirty} onPendingChange={setRebuildPending}/>}
    restoreRunning={!!context.publicationProgress&&context.locked}
    restoreProgress={context.publicationProgress&&<PublicationProgress progress={context.publicationProgress} onContinue={context.onPublicationRecovery}/>}
    onImported={finishBackupImport} onApplyRestored={context.onApplyRestored} onPrepareLegacyRestore={prepareLegacyForwardRestore}/>;
  const sourceFields=sharedAcquisition?<>
    <AcquisitionChannels onView={viewFile} readOnly={context.localReadOnly} warnings={importWarnings} sources={data.sources} disabled={disabled||!!channelEditor||!!channelRemoval||batchImport} limit={setupInputLimits(scheme).sources} showToolbar={false} onMaintain={pointSources.length?openChannelPoints:undefined} maintainDisabled={dirty} onEdit={editChannel} onRemove={index=>setChannelRemoval(index)} onExport={exportChannel} exportDisabled={dirty||!loaded?.revisionRowVersion||(!context.localForward&&(!context.revisionId||!(loaded.generationInputCurrent??loaded.generationCurrent)))} sourceRef={(id,node)=>{if(node)sourceRefs.current.set(id,node);else sourceRefs.current.delete(id);}} runtimeChannelId={runtimeTarget?.status==='found'?context.runtimeReference.channelId:undefined}/>
    {batchImport&&<BatchPointImport setup={data} client={client} isCurrent={()=>current.current&&callbacks.current.visible&&!callbacks.current.locked&&callbacks.current.epoch===context.epoch&&callbacks.current.project?.projectId===context.project?.projectId&&callbacks.current.revisionId===context.revisionId} onSessionExpired={()=>callbacks.current.onSessionExpired?.()} onClose={()=>setBatchImport(false)} onApply={(sources,rows)=>{
      const next=structuredClone(inputRef.current||emptySetup(context.project.projectId,scheme));next.sources.push(...sources);validateSetupFiles(next);const cleared=clearSequentialResolutions(next);edit(next);
      setImportEvidence(previous=>[...previous,...rows.flatMap(row=>row.result.files.map(entry=>({...entry,sourceSha256:row.upload.sha256,sourceSettingsSignature:fileReviewSignature(row.upload)})))]);
      setImportWarnings(previous=>[...previous,...rows.map(row=>({fileId:row.upload.fileId,sha256:row.upload.sha256,signature:warningSignature(row.upload),items:row.result.warnings||[],issues:row.result.issues,issueCount:row.result.issueCount}))]);
      setBatchImport(false);setMessage(cleared?'已加入采集通道，之前的顺序地址变更确认已清除；请重新检查并核对。':`已加入 ${sources.length} 条采集通道，请保存并生效。`);
    }}/>}
    {editingChannelIndex>=0&&<AcquisitionChannelDialog source={data.sources[editingChannelIndex]} creating={channelEditor.creating} busy={disabled||sclBusy} error={channelError} onCancel={cancelChannel} onApply={applyChannel} continueToEquipment={context.buildPath&&!context.auxiliarySetup}>{renderChannelFields(data.sources[editingChannelIndex],editingChannelIndex)}</AcquisitionChannelDialog>}
    {removingFileIndex>=0&&<Dialog title="移除点表" onClose={keepChannelFile} busy={disabled} footer={<>
      <button type="button" className="eg-button" disabled={disabled} onClick={keepChannelFile}>保留点表</button>
      <button type="button" className="eg-button primary" disabled={disabled} onClick={()=>{
        removeFile(editingChannelIndex,removingFileIndex);
        keepChannelFile();
      }}>确认移除</button>
    </>}>
      <p>确定从当前通道移除“{data.sources[editingChannelIndex].files[removingFileIndex].name}”及其核对设置吗？</p>
    </Dialog>}
    {channelRemoval!==null&&<Dialog title="移除采集通道" onClose={()=>setChannelRemoval(null)} busy={disabled} footer={<><button type="button" className="eg-button" disabled={disabled} onClick={()=>setChannelRemoval(null)}>取消</button><button type="button" className="eg-button primary" disabled={disabled} onClick={()=>{removeSource(channelRemoval);setChannelRemoval(null);}}>确认移除</button></>}><p>移除“{data.sources[channelRemoval]?.name}”及其点表？点击“保存并生效”后应用此修改。</p></Dialog>}
  </>:legacySourceFields;

  const stateSaveKey=()=>`state-defaults-save:${context.actorUserId||''}:${context.project?.projectId}:${revision.current}`;
  function rememberStateSave(pending){rememberPendingWrite(stateSaveKey(),pending);setStateSaveUnknown(pending);}
  async function finishStateSave(pending) {
    const operationId=pending.operationId;
    const receipt=await client.operation(operationId);
    if(receipt.operationId!==operationId||receipt.revisionId!==revision.current||receipt.action!=='save')throw Error('原操作凭证不匹配，保存结果仍待核验。');
    const result=await client.read(revision.current);
    if(!current.current)return;
    clearPendingWrite(stateSaveKey(),pending);
    setLoaded(result);setInput(editable(result.setup));setDirty(false);setStatePageDirty(false);setStateSaveUnknown(null);setUncertain(false);setFailure(false);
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
        const pending={operationId:'op-'+randomUuid()};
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
  const stateEditor=statePage&&loaded?.setup&&<StateDefaultsPage key={`${revision.current}:${loaded.setupRowVersion}`} value={data.stateDefaults} onReset={()=>{setStatePageDirty(false);setMessage('');setFailure(false);}} onDirty={setStatePageDirty} onSave={saveStateDefaults} busy={busy||context.locked} unknown={!!stateSaveUnknown} onReconcile={reconcileStateDefaults} message={message} failure={failure} applyPending={stateApplyPending}>
    <StateDefaultsApply channelOptions={(loaded?.setup?.sources||[]).map(source=>({id:source.channelId,name:source.name||source.channelId}))} onReload={()=>void load(revision.current,{preserveMessage:true})} onConfigure={()=>{setStatePage(false);setMessage('');setFailure(false);}} recoveryVersion={stateStorageVersion} context={{projectId:project.projectId,actorUserId:context.actorUserId,csrfToken:context.csrfToken,onSessionExpired:context.onSessionExpired}} setupClient={client} revisionId={revision.current} revisionRowVersion={loaded.revisionRowVersion} setupRowVersion={loaded.setupRowVersion} disabled={busy||context.locked||uncertain||statePageDirty||!!stateSaveUnknown} onPending={setStateApplyPending} onChanged={async()=>{const latest=await client.read(revision.current);if(!current.current)return;setLoaded(latest);setInput(editable(latest.setup));callbacks.current.onCommitted?.({revisionId:latest.revisionId,projectName:latest.projectName,revisionRowVersion:latest.revisionRowVersion,generated:false});}}/>
  </StateDefaultsPage>;
  const stateAvailable=sharedAcquisition&&context.revisionId&&loaded?.setup;
  const stateNavigationBlocked=statePageDirty||!!stateSaveUnknown||stateApplyPending||stateExternalPending;
  function openChannelPoints(id){
    if(pageNavigationBlocked||dirty||!pointSources.some(source=>source.channelId===id))return;
    setPointChannel(id);setPointKind('signal');setPointPage(true);setStatePage(false);
  }
  const pageNavigationBlocked=!!pointView||disabled||pointEditing||auxiliaryPending||!!channelEditor||!!channelRemoval||batchImport||stateNavigationBlocked;
  const canPrepareSettings=needsDraft&&!!context.onStartEditing;
  function editSetupSection(section){
    if(pageNavigationBlocked||dirty)return;
    setAdvancedOpen(false);
    if(!context.revisionId){
      if(!canPrepareSettings)return;
      resumeSetupSection.current=section;
      if(section==='points')setPointChannel(selectedPointChannel);else setPointPage(false);
      void callbacks.current.onStartEditing?.();
      return;
    }
    if(section==='station')setStationEditing(true);
    if(section==='states'){
      setStatePage(true);setPointPage(false);if(auxiliaryPage)closeAuxiliary();setMessage('');setFailure(false);
    }
  }
  const buildAcquisition=context.buildPath&&!context.auxiliarySetup&&!pointPage&&!statePage&&!auxiliaryPage;
  const buildReady=canReviewSavedForwardSetup({loaded,revisionId:context.revisionId,dirty,uncertain,forwardingRequired:false})
    &&data.sources.length>0&&data.sources.every(source=>sourceHasPoints(source));
  const buildNavigationBlocked=pageNavigationBlocked||stationPending||stationEditing||advancedOpen||!!importProgress||!!importNotice||setupReadFailure;
  useEffect(()=>{
    if(!buildAdvance)return;
    if(!context.visible||!buildAcquisition||dirty||uncertain){setBuildAdvance('');return;}
    if(!buildReady||buildNavigationBlocked||!context.canOpenBuildEquipment||buildAdvance!==context.revisionId)return;
    setBuildAdvance('');
    queueMicrotask(()=>{if(current.current&&callbacks.current.visible)callbacks.current.openBuildEquipment?.(buildAdvance);});
  },[buildAdvance,buildReady,buildAcquisition,buildNavigationBlocked,context.canOpenBuildEquipment,context.visible,context.revisionId,dirty,uncertain]);
  useEffect(()=>{
    if(!context.visible||!buildAcquisition||!context.buildStationRequested||buildNavigationBlocked||dirty||!loaded?.setup||loaded.revisionId!==context.revisionId)return;
    if(callbacks.current.takeBuildStationRequest?.(context.revisionId))setStationEditing(true);
  },[context.visible,buildAcquisition,context.buildStationRequested,buildNavigationBlocked,dirty,loaded,context.revisionId]);
  if(!context.visible)return null;
  if(!backupOnly&&context.revisionId&&setupReadFailure)return <section className="project-setup" aria-label="采集配置读取失败"><p className="ps-message ps-error" role="alert">{message||'采集配置读取失败，请重新读取。'}</p><button type="button" disabled={busy||context.locked} onClick={()=>void load()}>重新读取采集配置</button></section>;
  if(business&&scheme&&scheme!==business)return <section className="project-setup"><h1>当前工程类型与所选业务不一致</h1><p>请联系管理员核对当前业务设置。已有工程类型与配置保持原样。</p><button type="button" disabled={disabled} onClick={()=>context.onAdvanced?.('acquisition')}>查看公共采集配置</button></section>;
  if(context.auxiliarySetup&&context.revisionId&&!loaded)return <p role="status">正在读取辅控工程资料…</p>;
  if(context.auxiliarySetup&&ready&&!needsDraft&&!preview&&scheme==='auxiliary'&&(!loaded?.setup||loaded.setup.auxiliaryDraft||(!loaded.setup.sources.length&&!loaded.setup.drawings.length&&!loaded.generationCurrent)))return <AuxiliaryCreation context={{...context,setupClient:client,onRecoveryChanged:refreshConfigurationRecovery}} initialState={loaded} onBack={()=>context.onCloseAuxiliary?.()} onPreview={async state=>{await load(state.revisionId);}}/>;
  if(backupOnly)return <section className="project-setup project-setup--central pc-module-page" aria-label={backupTitle}>
    {backupControl||<div className="pc-module-body pc-module-body--inset ps-backup-dialog ps-backup-page">
      {!context.directoryReadFailed&&<p role="status">{!supportsProjectBackup?'集控业务暂未开放备份与还原。':context.loading?'正在读取工程…':context.directoryMessage||'当前没有可读取的工程。'}</p>}
      {backupNotices}
    </div>}
  </section>;
  const cadFiles = <div className="ps-field"><label htmlFor="ps-cad">CAD 文件 <span>可选</span></label><input id="ps-cad" type="file" multiple accept=".dxf,.dwg" disabled={disabled} onChange={e=>{void addFiles([...e.target.files],undefined,true);e.target.value='';}}/><small>DXF / DWG · 单份 2 MiB，原始文件合计 8 MiB。DWG 由服务器转换，保留原件；生成后配置图层、底图与设备位置。</small>{data.drawings.map((f,j)=><div className="ps-drawing" key={f.fileId}><span>{f.name}{!f.contentBase64&&<a href={'/api/v1/engineering/file?'+new URLSearchParams({projectId:project.projectId,revisionId:revision.current,fileId:f.fileId})}> 下载原图</a>}</span><label className="ps-file-action">替换原图<input type="file" accept=".dxf,.dwg" disabled={disabled} aria-label={`替换原图 ${f.name}`} onChange={e=>{void replaceFile(e.target.files[0],undefined,j,true);e.target.value='';}}/></label><button type="button" disabled={disabled} onClick={()=>{const next=structuredClone(data);next.drawings.splice(j,1);edit(next);}}>移除</button></div>)}</div>;
  const applyBlocked=context.localForward?context.localReadOnly||statePage||(pointPage?disabled||pointEditing||!(pointStageDirty||controlPointDirty):quickActionBlocked||!dirty):(statePage?disabled||stateNavigationBlocked:pointPage?disabled||pointEditing:quickActionBlocked)||context.publicationDenied;
  const showBuildPath=buildAcquisition&&ready&&!context.loading;
  const importingBuildPoints=showBuildPath&&!context.buildPublishing&&!stationEditing;
  const continueBuild=()=>{
    if(!data.sources.length)addSource();
    else if(buildReady)callbacks.current.openBuildEquipment?.(context.revisionId);
    else void saveQuickAndContinue({publish:false,continueBuild:true});
  };
  const cancelBlocked=pageNavigationBlocked||stationPending||stationEditing;
  const cancelAction=(context.onCancelMaintenance||dirty||pointStageDirty||controlPointDirty)&&
    <button type="button" className="eg-button" disabled={cancelBlocked} onClick={()=>setDiscardLocal('exit')}>取消修改</button>;
  function discardChanges(){
    if(cancelBlocked)return;
    const exit=discardLocal==='exit'&&!!context.onCancelMaintenance;
    const preserve=exit&&pointPage&&!context.localForward;
    if(preserve)preservePointPageOnExit.current=true;
    if(exit&&!context.onCancelMaintenance()){
      preservePointPageOnExit.current=false;return;
    }
    setDiscardLocal(false);
    clearPointStage();clearControlPointStage();
    if(loaded?.setup)setInput(editable(loaded.setup));
    setDirty(false);setPlan(null);setImportEvidence([]);setImportWarnings([]);setMessage('');setFailure(false);
    if(!exit)void load();
  }
  const projectActions=sharedAcquisition&&ready&&!context.loading&&!auxiliaryPage&&!!context.revisionId&&!context.localReadOnly
    &&(showBuildPath?(context.buildPublishing?null:<button type="button" disabled={applyBlocked||buildNavigationBlocked} onClick={()=>void saveQuickAndContinue()}>提前发布当前草稿（可选）</button>)
      :<>{cancelAction}<button type="button" className="ps-primary" disabled={applyBlocked} onClick={()=>context.localForward&&pointPage?(controlPointDirty?void applyStagedControlPoints():void applyStagedPoints()):pointPage||statePage?requestPublish():void saveQuickAndContinue()}>{busy?'处理中…':'保存并生效'}</button></>);
  const fitAcquisition=context.singlePage&&projectActions&&!!context.revisionId&&!showBuildPath&&!pointPage&&!statePage&&!auxiliaryPage;
  const localNotice=context.localForward&&!failure?localForwardSaveNotice(message,localRuntime,loaded?.revisionRowVersion):{message,failure:false};
  const showProjectStatus=!pointPage||context.localForward||!project?.activeRevisionId;
  const maintenanceActions=!!context.revisionId&&(pointPage||statePage)&&projectActions;
  const projectHeader=project&&showProjectStatus&&<div className="ps-heading-meta central-project-meta">
    <div className="ps-heading-chips"><span className="ps-tag">{context.localForward?localForwardRuntimeTitle(localRuntime,loaded?.revisionRowVersion):(project.activeRevisionId?'已有运行配置':'尚未发布')}</span></div>
  </div>;
  const startLocal=<div className="ps-channel-toolbar-actions">
    <span className="ps-tag" role="status">已发布 · 只读</span>
    <button type="button" className="eg-button primary" disabled={pageNavigationBlocked||!context.onStartEditing}
      onClick={context.onStartEditing}>开始编辑</button>
  </div>;
  const centralHeaderSlot=sharedAcquisition&&!(context.singlePage&&needsDraft)?globalThis.document?.getElementById('central-project-header-slot'):null;
  return <>
    {viewed&&context.visible&&<PointFileDialog key={viewed.fileId} file={viewed} channelId={viewSource.channelId} client={client}
      initialTab={pointView.initialTab} disabled={disabled} report={reportFor(viewed)} evidence={importEvidence}
      onCheck={()=>recheckSelectedSheet(inputRef.current,viewed)} adviceForIssue={adviceForIssue}
      onApply={context.localReadOnly?null:reviews=>fileEdit(viewSourceIndex,viewFileIndex,'sheetReviews',reviews)}
      onClose={closePointFile}/>}
    <PointFileProgress progress={importProgress}/>
    {discardLocal&&<CancelMaintenanceDialog busy={cancelBlocked} onClose={()=>setDiscardLocal(false)} onConfirm={discardChanges}
      exitsEdit={discardLocal==='exit'&&!!context.onCancelMaintenance} keepsDraft={!context.localForward}/>}
    {importNotice&&<Dialog title={importNotice.title} onClose={()=>setImportNotice(null)} footer={<button type="button" className="eg-button eg-button-primary" onClick={()=>setImportNotice(null)}>知道了</button>}>
      <p>{importNotice.names.join('、')}</p><ul className="ps-import-issues">{importNotice.issues.map((issue,index)=><li key={index}>{issue.name&&importNotice.names.length>1?`${issue.name}：`:''}{issue.row>0?`第 ${issue.row} 行：`:''}{issueMessage(issue,business)}{adviceForIssue(issue,business)&&<small>{adviceForIssue(issue,business)}</small>}</li>)}</ul>
      {importNotice.issueCount>importNotice.issues.length&&<p>共 {importNotice.issueCount} 项问题，仅显示前 {importNotice.issues.length} 项。</p>}
      <p>{importNotice.requiresSourceFix?'此次点表未导入，请在原 Excel 中补全连续序号后重新选择文件。':'请替换点表，或在点表高级设置中调整后重新保存。'}</p>
    </Dialog>}
    {centralHeaderSlot&&projectHeader&&createPortal(projectHeader,centralHeaderSlot)}
    <div className={`project-setup${sharedAcquisition?' project-setup--central':''}${fitAcquisition?' pc-module-page project-setup--acquisition-fit':sharedAcquisition&&ready&&!showBuildPath&&!auxiliaryPage&&(needsDraft||pointPage||statePage)?' pc-module-page':''}${context.auxiliarySetup?' pc-task-host':''}${context.localForward?' project-setup--local-forward':''}`}>
    {showBuildPath&&<AuxiliaryBuildPath step={context.buildPublishing?5:stationEditing?1:2}
      canOpen={step=>step===1&&!context.buildPublishing&&!buildNavigationBlocked&&!dirty&&!!loaded?.setup}
      onStep={()=>setStationEditing(true)}
      secondaryAction={importingBuildPoints&&data.sources.length>0&&<button type="button"
        disabled={buildNavigationBlocked||data.sources.length>=setupInputLimits(scheme).sources}
        onClick={addSource}>继续导入点表</button>}
      action={context.buildPublishing
        ?buildReady&&context.canOpenBuildEquipment&&!buildNavigationBlocked&&<button type="button" onClick={()=>callbacks.current.openBuildEquipment?.(context.revisionId)}>返回设备与图纸</button>
        :!stationEditing&&<button type="button" className="ps-primary"
        disabled={buildNavigationBlocked||(data.sources.length>0&&quickActionBlocked)||(buildReady&&!context.canOpenBuildEquipment)}
        onClick={continueBuild}>
        {busy?'处理中…':!data.sources.length?'导入本站点表':buildReady?'继续设备核对':'检查点表并继续'}
      </button>}>
      {context.buildPublishing?'启用完成后进入本站监控。':stationEditing?null:buildReady?'已读取当前草稿中的采集配置，可继续核对设备。':'为采集装置导入点表、填写 IP，检查通过后进入设备核对。'}
    </AuxiliaryBuildPath>}
    {(pointPage||statePage)&&!centralHeaderSlot&&projectHeader}
    {sharedAcquisition&&ready&&!importingBuildPoints&&!buildDraftPending&&<AcquisitionHeader page={pointPage?'points':statePage||auxiliaryPage?'advanced':'acquisition'} blocked={pageNavigationBlocked} pointsDisabled={(!context.revisionId&&!needsDraft)||pageNavigationBlocked||dirty}
      onAcquisition={()=>{if(pointStageDirty||controlPointDirty){setDiscardLocal('stay');return;}resumeSetupSection.current='';setPointPage(false);setStatePage(false);if(auxiliaryPage)closeAuxiliary();}}
      onPoints={()=>{if(!pointPage){setPointChannel(pointSources[0]?.channelId||'');setPointKind('signal');}setPointPage(true);setStatePage(false);if(auxiliaryPage)closeAuxiliary();}}
      pointActions={<><IconButton label="刷新" icon={<ArrowClockwise size={18}/>} help="刷新点表"
        disabled={pageNavigationBlocked||dirty||pointStageDirty||controlPointDirty||!selectedPointChannel}
        onClick={()=>refreshPointRead(value=>value+1)}/>{context.localReadOnly?startLocal:localEditing?maintenanceActions:context.revisionId
        ? (maintenanceActions||<span className="ps-tag" role="status">{context.pointContext?.editable?'编辑中':'当前只读'}</span>)
        : <><span className="ps-tag" role="status">已发布 · 只读</span><button type="button" className="eg-button primary"
          disabled={!canPrepareSettings||pageNavigationBlocked||dirty||context.creatingDraft}
          onClick={()=>editSetupSection('points')}>{context.creatingDraft?'正在准备编辑…':'开始编辑'}</button></>}</>}
      actions={context.localReadOnly?startLocal:waitingForDraft?<div className="ps-channel-toolbar-actions">
        <button type="button" className="eg-button primary" disabled={pageNavigationBlocked||!context.onStartEditing} onClick={context.onStartEditing}>{context.creatingDraft?'正在准备配置…':'开始配置'}</button>
      </div>:needsDraft?<div className="ps-channel-toolbar-actions">
        {context.onPublicationDetails&&<button type="button" className="eg-button" onClick={context.onPublicationDetails}>{context.publicationDetailsVisible?'收起发布详情':'查看发布详情'}</button>}
        <button type="button" className="eg-button primary" disabled={pageNavigationBlocked||!canPrepareSettings} onClick={context.onStartEditing}>修改工程配置</button>
        <IconButton label="高级配置" className="ps-advanced-button" icon={<GearSix size={18}/>} help="站点信息、状态含义和历史设置" disabled={pageNavigationBlocked||!canPrepareSettings} onClick={()=>setAdvancedOpen(true)}/>
      </div>:<AcquisitionChannelActions sources={data.sources} disabled={disabled||!!channelEditor||!!channelRemoval||batchImport} limit={setupInputLimits(scheme).sources}
        toolbarActions={<>{context.localForward&&backupControl}{!context.localForward&&<IconButton label="高级配置" className="ps-advanced-button" icon={<GearSix size={18}/>} help="站点信息、状态含义和历史设置" disabled={pageNavigationBlocked||dirty} onClick={()=>setAdvancedOpen(true)}/>}</>}
        onAdd={addSource} onBatchImport={()=>setBatchImport(true)} applyAction={localEditing?projectActions:undefined}/>}/>}
    {advancedOpen&&<AcquisitionAdvancedSettings business={business} blocked={pageNavigationBlocked||dirty}
      localSettings={localSettings}
      stateDisabled={!stateAvailable&&!canPrepareSettings}
      onStationInfo={canPrepareSettings||stateAvailable?()=>editSetupSection('station'):undefined}
      historyRecordingEnabled={data.historyRecordingEnabled===true}
      onHistoryRecordingChange={enabled=>{edit({...inputRef.current,historyRecordingEnabled:enabled});setMessage('留史设置已修改，请保存并生效。');}}
      historyRetentionDays={data.historyRetentionDays??1095}
      historyAutoCleanupEnabled={data.historyAutoCleanupEnabled===true}
      editingRequired={!context.revisionId}
      onEditHistory={canPrepareSettings?()=>editSetupSection('history'):undefined}
      onHistoryRetentionDays={(days,automatic)=>{const next=structuredClone(inputRef.current);next.historyRetentionDays=days;next.historyAutoCleanupEnabled=automatic;edit(next);setMessage('历史保留设置已修改，请保存并生效。');}}
      onClose={()=>setAdvancedOpen(false)}
      onStateDefaults={()=>editSetupSection('states')}
      />}
    {stationEditing&&loaded?.setup&&<StationInformationEditor state={loaded} client={client} onPendingChange={setStationPending} onClose={()=>setStationEditing(false)} onSaved={stationInfoSaved}/>}
    <PublicationProgress progress={context.publicationProgress||pipelineProgress} versions={context.publicationVersions} onContinue={context.onPublicationRecovery}/>
    {stateExternalPending&&!statePage&&<p className="ps-message" role="status">本工程有待核查的状态含义写入；请先完成当前编辑，再进入状态含义预设核查。</p>}
    {statePage&&stateEditor}
    {pointPage&&!statePage&&sharedAcquisition&&(context.revisionId||publishedPointRevision)&&<section className="ps-point-maintenance pc-module-body" aria-label="采集点维护">
      <aside className="pc-point-tree" aria-label="采集通道">
        <div className="pc-point-tree__heading"><strong>采集通道</strong><span>{pointSources.length}</span></div>
        <nav className="pc-point-tree__list" aria-label="按通道筛选">
          {pointSources.map(source=><button className="pc-point-tree__item" type="button" key={source.channelId}
            title={source.name||source.channelId} aria-pressed={selectedPointChannel===source.channelId}
            disabled={pointEditing} onClick={()=>setPointChannel(source.channelId)}>{source.name||source.channelId}</button>)}
        </nav>
      </aside>
      {selectedPointChannel||publishedDirectory?.sources?<ScadaPoints key={context.localForward?pointStageVersion:undefined}
        context={{...context.pointContext,refreshVersion:JSON.stringify([context.pointContext?.refreshVersion,pointReadEpoch]),actorUserId:context.actorUserId,revisionId:context.revisionId||publishedPointRevision,business,
          published:!!publishedPointRevision,modelOwnedMms:pointSources.some(source=>source.channelId===selectedPointChannel&&source.protocolId==='iec61850'),localReadOnly:context.localReadOnly,pointStage:localEditing?pointStage:undefined,controlPointStage:localEditing?controlPointStage:undefined,
          editable:!!context.revisionId&&!!context.pointContext?.editable&&!disabled&&!(pointStageDirty&&['control','setpoint'].includes(pointKind))&&!(controlPointDirty&&!['control','setpoint'].includes(pointKind))}}
        embedded drawer fixedChannelId={selectedPointChannel} selectedPointKind={pointKind} onPointKindChange={setPointKind}
        channelOptions={pointSources.map(source=>({id:source.channelId,name:source.name||source.channelId}))}
        onEditorChange={setPointEditing}/>
      :<section className="eg-list-pane ps-point-placeholder"><div className="eg-empty">
        <strong>{publishedDirectory?.error?'读取采集通道失败':loaded?.setup&&!publishedPointRevision?'暂无采集通道':'正在读取采集通道'}</strong>
        {publishedDirectory?.error?<><p role="alert">{publishedDirectory.error}</p><button type="button" className="eg-button"
          onClick={()=>retryPublishedChannels(value=>value+1)}>重新读取</button></>:loaded?.setup&&!publishedPointRevision&&<p>请先在采集配置中添加通道。</p>}
      </div></section>}
    </section>}
    {statePage&&maintenanceActions&&<footer className="pc-module-footer" aria-label="状态含义预设操作">{maintenanceActions}</footer>}
    {auxiliaryPage==='drawings'&&!statePage?<AuxiliaryDrawingImport key={`${project.projectId}:${context.revisionId}:${context.epoch}`} context={{...context,projectId:project.projectId,revisionId:context.revisionId,setupClient:client}} onClose={closeAuxiliary} onPendingChange={setAuxiliaryPending} onSaved={info=>{setLoaded(info);setInput(editable(info.setup));callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:false});}}/>:auxiliaryPage&&!statePage&&<ProjectSetup context={{...context,auxiliarySetup:true,onPendingChange:setAuxiliaryPending,onCloseAuxiliary:closeAuxiliary}}/>}
    {(configurationRecovery.length>0||recoveryError)&&<section className="ps-card ps-publication-recovery" aria-label="配置草稿与任务恢复"><h2>配置草稿与任务恢复</h2><p>{recoveryError||'发现原配置操作。核查只读取原状态，不会自动保存或发布。'}</p><button type="button" disabled={busy} onClick={()=>void (context.localForward?refreshConfigurationRecovery():recoverConfiguration('query'))}>核查原操作</button>{context.localForward&&configurationRecovery.map(record=><div key={record.draftId}><p>草稿 {record.draftId} · {record.state}</p>{!record.dispatchUncertain&&!record.replacementPending&&record.state==='draft'&&<button type="button" disabled={busy||dirty||pointEditing||statePageDirty||auxiliaryPending||record.baseGeneration!==loaded?.revisionRowVersion} onClick={()=>record.source==='codexMcp'?setMcpReview(record.draftId):void recoverConfiguration('publish',record)}>{record.source==='codexMcp'?'核对 Codex 草稿':'继续发布已保存草稿'}</button>}{['draft','failed'].includes(record.state)&&!record.dispatchUncertain&&<><button type="button" disabled={busy||dirty||pointEditing||statePageDirty||auxiliaryPending||record.baseGeneration!==loaded?.revisionRowVersion} onClick={()=>void recoverConfiguration('edit',record)}>恢复草稿编辑</button><button type="button" disabled={busy||dirty||pointEditing||statePageDirty||auxiliaryPending} onClick={()=>void recoverConfiguration('discard',record)}>丢弃未发布草稿</button></>}</div>)}</section>}
    {openMcpDraft&&loaded&&!backupOnly&&<McpDraftReview key={openMcpDraft} draftId={openMcpDraft}
      csrfToken={context.csrfToken} onSessionExpired={context.onSessionExpired} onClose={closeMcpDraft} busy={busy} publishError={failure?message:recoveryError}
      blocked={dirty||pointEditing||statePageDirty||auxiliaryPending||context.locked||!!recoveryError}
      onPublish={async record=>{if(await recoverConfiguration('publish',record))closeMcpDraft();}}/>}
    <div className="ps-acquisition-content" hidden={(pointPage||statePage||auxiliaryPage)&&sharedAcquisition}>
    {!context.auxiliarySetup&&<header className="ps-heading" hidden={(context.singlePage&&needsDraft)||!!(centralHeaderSlot&&sharedAcquisition)}>{!sharedAcquisition&&<div>{!context.singlePage&&<div className="ps-eyebrow">工程配置</div>}<div className="ps-title-row"><h1>{preview?'工程预览':scheme?'配置工程资料':'开始配置当前工程'}</h1></div><p>{preview?'以下画面来自已保存的工程草稿，数值在发布并完成同步后显示。':'先提供点表，系统自动检查并生成基础配置。需要补充的信息会在检查后展开。'}</p></div>}
      {!centralHeaderSlot&&projectHeader}</header>}
    {sharedAcquisition&&localNotice.message&&!context.publicationProgress&&!pipelineProgress&&<p className={failure||localNotice.failure?'ps-message ps-error':'ps-message'} role={failure||localNotice.failure?'alert':'status'}>{localNotice.message}</p>}

    {context.localForward&&uncertain&&<button type="button" disabled={busy} onClick={()=>void load(context.revisionId)}>读取当前配置和运行状态</button>}
    {context.runtimeReference&&<div className="ps-runtime-context" role="status"><strong>来自运行排障：{context.runtimeReference.name||'所选通道'}</strong><p>{runtimeTarget?.status==='found'?'已定位对应采集装置。草稿参数可能与运行版本不同；保存后仍需发布。':context.runtimeReference.destinationId?'已定位转发配置；请在下方展开区核对原目标。':loaded?runtimeTarget?.message:'正在读取对应草稿。'}</p><button type="button" disabled={disabled||dirty} onClick={context.onReturnRuntime}>返回运行排障</button></div>}
    {context.publicationRecovery&&!context.publicationProgress&&<section className="ps-card ps-publication-recovery" role="status" aria-label="原发布任务状态"><h2>{context.publicationRecovery.phase==='restoring'?'正在读取原发布任务':'原发布任务状态'}</h2><p>{context.publicationRecovery.message}</p>{context.publicationRecovery.publicationId&&<details><summary>任务与版本信息 · {context.publicationRecovery.status}</summary><p>任务：{context.publicationRecovery.publicationId}</p><p>版本：{context.publicationRecovery.revisionId} · 节点：{context.publicationRecovery.nodeId}</p></details>}<button type="button" disabled={context.publicationRecovery.phase==='restoring'||busy||dirty||cadPending||runtimePending||quickForwardPending} onClick={()=>callbacks.current.onPublicationRecovery?.()}>{context.publicationRecovery.nodeOffline?'重新检查节点状态':context.publicationRecovery.phase==='read_denied'?'重新核验发布权限':context.publicationRecovery.phase==='restore_error'?'重新读取原任务':context.publicationRecovery.phase==='review'?'发布':context.publicationRecovery.phase==='pending'?'发布':'查看发布进度'}</button>{context.publicationRecovery.canCancel&&<button type="button" disabled={busy} onClick={()=>callbacks.current.onCancelPublication?.()}>取消未发布任务</button>}</section>}
    {!sharedAcquisition&&ready&&!(context.singlePage&&needsDraft)&&<div className="ps-toolbar ps-main-toolbar" role="group" aria-label="工程配置操作">
      {!sharedAcquisition&&ready&&!(context.singlePage&&needsDraft)&&<>{context.revisionId&&<IconButton label="重新读取已保存资料" icon={<ArrowClockwise size={18}/>} disabled={disabled||dirty||quickForwardPending||receiverPending} help={dirty?'请先处理未保存修改':'重新读取已保存的工程资料'} onClick={()=>void load()}/>}{!context.singlePage&&<button type="button" disabled={disabled||dirty||quickForwardPending||receiverPending||context.setupNavigationLocked} onClick={()=>callbacks.current.onAdvanced?.('acquisition')}>详细配置</button>}{project.activeRevisionId&&context.onRuntime&&<button type="button" disabled={disabled||dirty||quickForwardPending||receiverPending} onClick={()=>callbacks.current.onRuntime?.()}>进入运行监控</button>}</>}

    </div>}
    {!ready?!context.directoryReadFailed&&<p role="status">{context.loading?'正在读取工程…':context.directoryMessage||'当前没有可配置的工程，请联系管理员分配工程权限。'}</p>:<>
      {context.projects?.length>1&&<label>当前工程<select value={project.projectId} disabled={disabled||dirty||quickForwardPending||receiverPending} onChange={e=>callbacks.current.onProjectChange?.(e.target.value)}>{context.projects.map(p=><option key={p.projectId} value={p.projectId}>{p.name}</option>)}</select></label>}
      {buildDraftPending?<div className="ps-channel-empty">
        {context.buildDraftError?<><p role="alert">{context.buildDraftError}</p>
          <button type="button" className="eg-button" disabled={context.loading||context.locked} onClick={context.onReadBuildDraft}>重新读取建站草稿</button>
        </>:<span role="status">正在读取建站草稿…</span>}
      </div>:waitingForDraft?<div className="ps-channel-empty">暂无已发布的工程配置</div>:needsDraft&&sharedAcquisition?<div className="ps-card ps-forward-card">
        <QuickForwardSetup business={business}>
          {publishedDirectory?.error?<div className="ps-channel-empty">
            <p role="alert">{publishedDirectory.error}</p>
            <button className="eg-button" type="button" onClick={()=>retryPublishedChannels(value=>value+1)}>重新读取</button>
          </div>:publishedDirectory?.sources?<AcquisitionChannels sources={publishedDirectory.sources} showToolbar={false} readOnly disabled={pageNavigationBlocked} onMaintain={openChannelPoints}/>:
            <div className="ps-channel-empty" role="status">正在读取已发布采集通道…</div>}
        </QuickForwardSetup>
      </div>:needsDraft?<div className="ps-card ps-published-summary"><div className="ps-published-heading"><h2>当前配置</h2><span className="ps-tag">已发布</span></div>{!pointPage&&<PublishedSummary context={context}/>}<div className="ps-published-actions"><button className="ps-primary" disabled={disabled} onClick={()=>callbacks.current.onStartEditing?.()}>修改工程配置</button>{!sharedAcquisition&&context.onRuntime&&<button type="button" disabled={disabled} onClick={()=>callbacks.current.onRuntime?.()}>查看实时数据</button>}{context.onPublicationDetails&&<button type="button" onClick={()=>callbacks.current.onPublicationDetails?.()}>{context.publicationDetailsVisible?'收起发布详情':'查看发布详情'}</button>}</div></div>:!scheme?<div className="ps-modes" aria-label="选择业务类型">{modes.filter(([key])=>!business||key===business).map(([key,title,description])=><button key={key} type="button" disabled={disabled} onClick={()=>{setScheme(key);setInput(emptySetup(project.projectId,key));setName(project.name==='默认工程'?'':project.name);}}><span className="ps-mode-icon">{key==='forward'?'⇄':key==='auxiliary'?'▦':'▤'}</span><strong>{title}</strong><span>{description}</span><small>选择并开始配置 →</small></button>)}</div>:preview&&!sharedAcquisition?<>
        <div className={context.auxiliarySetup?"pc-task-toolbar":"ps-preview-bar"}><div><span className="ps-tag">草稿预览 · 待发布</span></div><div><button type="button" disabled={disabled||quickForwardPending} onClick={()=>setPreview(false)}>返回资料配置</button>{scheme==='central'&&context.canOpenForwarding&&<button type="button" disabled={disabled||context.setupNavigationLocked} onClick={()=>callbacks.current.onAdvanced?.('forwarding')}>配置转发映射</button>}{scheme==='central'&&context.canOpenScreens&&<button type="button" disabled={disabled||context.setupNavigationLocked} onClick={()=>callbacks.current.onAdvanced?.('screens')}>编辑一次接线图</button>}<button className={context.auxiliarySetup?"pc-control pc-control--primary":"ps-primary"} disabled={disabled||quickForwardPending||context.publicationDenied} onClick={requestPublish}>检查并发布</button></div></div>
        {scheme==='central'&&<p className="ps-central-preview-note">请先保存转发映射和画面修改，再检查发布；草稿画面不显示实时数据。</p>}
        <div className={context.auxiliarySetup?"pc-task-counts":"ps-stats"}>{[['采集通道',loaded?.channelCount],['逻辑点',loaded?.pointCount],...(scheme==='central'?[['监视画面',loaded?.screenCount]]:[])].map(([label,count])=><div key={label}><strong>{count||0}</strong><span>{label}</span></div>)}</div>
        {!forwardOnly&&loaded?.setup?.auxiliaryDraft&&<AuxiliaryRuntime key={JSON.stringify([project.projectId,loaded.revisionId,context.epoch])} context={{projectId:project.projectId,revisionId:loaded.revisionId,actorUserId:context.actorUserId,epoch:context.epoch,setupClient:client,onRecoveryChanged:refreshConfigurationRecovery,csrfToken:context.csrfToken,locked:busy||context.locked||uncertain||cadPending,onSessionExpired:context.onSessionExpired}} state={loaded} onPendingChange={setRuntimePending} onSaved={async info=>{setLoaded(info);setInput(editable(info.setup));setPreview(true);callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:info.generationCurrent});}}/>}
        {!forwardOnly&&scheme!=='central'&&pdfStructure&&<div className="ps-toolbar"><button type="button" disabled={disabled||dirty} onClick={()=>void generateLayout()}>从图纸生成轮廓与临时布点</button><small>保留人工位置，生成结果只保存到草稿。</small></div>}{!forwardOnly&&scheme!=='central'&&!!loaded?.setup?.drawings.length&&<div className="ps-toolbar"><button type="button" disabled={disabled} aria-pressed={!cadOpen} onClick={()=>setCadOpen(false)}>{pdfStructure?'固定业务页面':'监视画面预览'}</button><button type="button" disabled={disabled} aria-pressed={cadOpen} onClick={()=>setCadOpen(true)}>{pdfStructure?'平面图与点位布置':'CAD 底图与设备定位'}</button></div>}
        {scheme!=='central'&&cadOpen&&pdfStructure?<CadEngineeringPanel key={JSON.stringify([loaded.revisionId,placementReference?.screenId])} context={{business,projectId:project.projectId,revisionId:loaded.revisionId,csrfToken:context.csrfToken,locked:busy||context.locked||uncertain,placement:true,openReference:placementReference,onSessionExpired:context.onSessionExpired}} onPendingChange={setCadPending} onSaved={async()=>{const info=await client.read(revision.current);if(!current.current)return;setLoaded(info);setInput(editable(info.setup));if(!forwardOnly)await loadScenes(info.revisionId);callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:true});}}/>:scheme!=='central'&&cadOpen&&loaded?.setup?.drawings.length?<CadEngineeringPanel context={{business,projectId:project.projectId,revisionId:revision.current,csrfToken:context.csrfToken,locked:busy||context.locked||uncertain,onSessionExpired:context.onSessionExpired}} drawings={loaded.setup.drawings} onPendingChange={setCadPending} onSaved={async()=>{const info=await client.read(revision.current);if(!current.current)return;setLoaded(info);setInput(editable(info.setup));if(!forwardOnly)await loadScenes(info.revisionId);callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:true});}}/>:scheme==='auxiliary'?<AuxiliaryPreview context={{projectId:project.projectId,revisionId:loaded.revisionId,refreshVersion:loaded.revisionRowVersion,onSessionExpired:context.onSessionExpired}} projectName={loaded.projectName} onOpenPlacement={reference=>{setPlacementReference(reference);setCadOpen(true);}}/>:scenes.length>0?<div className="ps-preview"><nav aria-label="生成的监视画面">{scenes.map(s=><button key={s.screenId} aria-current={scene?.screenId===s.screenId?'page':undefined} disabled={busy} onClick={()=>void selectScene(s.screenId)}>{s.name}</button>)}</nav>{scene&&<div className="ps-canvas"><SceneSvg scene={scene}/></div>}</div>:<div className="ps-card"><h2>采集配置已生成</h2><p>可进入详细配置设置转发映射，检查完成后再发布。</p></div>}
      </>:<form onSubmit={check}>

        <div className={`ps-card${sharedAcquisition?" ps-forward-card":""}`}><div className="ps-card-title">{!sharedAcquisition&&<h2>工程资料</h2>}{!business&&<button type="button" disabled={disabled||!!loaded?.setup||dirty} onClick={()=>setScheme('')}>更换业务类型</button>}</div>
          {!sharedAcquisition&&<div className="ps-field"><label htmlFor="ps-name">工程名称</label><input id="ps-name" maxLength={128} value={name} required disabled={disabled||!initial} onChange={e=>{setName(e.target.value);setDirty(true);}} placeholder={scheme==='central'?'例如：110kV 城南站集控工程':'例如：110kV 城南站辅控系统'}/><small>{modes.find(m=>m[0]===scheme)?.[1]} · 一个当前工程，按来源添加采集通道。</small></div>}
          {forwardOnly&&plan&&<div className="ps-card" role="status"><strong>点表检查结果{dirty?'（上次检查）':''}</strong><p>已识别：遥信 {plan.candidates.filter(point=>point.type==='single_point'||point.type==='double_point').length}，遥测 {plan.candidates.filter(point=>point.type==='analog').length}，其他 {plan.candidates.filter(point=>!['single_point','double_point','analog'].includes(point.type)).length}。{plan.issueCount?`另有 ${plan.issueCount} 条检查记录需要处理，部分行尚未识别。`:''}</p>{plan.candidates.some(point=>point.unitRecognition==='name_explicit')&&<p>已从点名明确标注自动识别 {plan.candidates.filter(point=>point.unitRecognition==='name_explicit').length} 个单位；请核对，人工修改优先保留。</p>}{plan.candidates.some(point=>point.type==='analog'&&!point.unit)&&<p>其中 {plan.candidates.filter(point=>point.type==='analog'&&!point.unit).length} 个遥测点未填写单位；可在本页点位高级设置中手动或批量设置，不会自动换算数值。</p>}</div>}

          {sharedAcquisition?<QuickForwardSetup business={business} actions={!context.localForward&&!pointPage&&!statePage&&projectActions}>{sourceFields}</QuickForwardSetup>:sourceFields}
          {!sharedAcquisition&&scheme!=='central'&&cadFiles}
        </div>
        {forwardOnly&&plan&&<SemanticReview candidates={plan.candidates} stale={dirty}/>}
        {forwardOnly&&Object.keys(data.resolutions||{}).some(key=>key.startsWith('ioa.'))&&<div className="ps-card"><p>当前资料中有顺序地址变更的确认。如需重新选择，可清除这些确认并重新检查；其他差异处理保留。</p><button type="button" disabled={disabled} onClick={clearAddressConfirmations}>清除顺序地址变更确认并重新检查</button></div>}
        {forwardOnly&&plan&&data.sources.some(source=>source.files.some(file=>file.ioaStart!==undefined))&&<details className="ps-card ps-address-preview"><summary>查看地址检查样例（可选）</summary><p>以下为地址检查样例；发布摘要中可查看完整映射。请核对与实际装置一致。{dirty?'资料已修改，以下为上次检查结果，请重新检查。':''}</p>{plan.ready&&!readyForConfirmation&&<p>尚未取得完整的地址样例，请重新检查；不能生成草稿。</p>}{data.sources.flatMap(source=>source.files.filter(file=>file.ioaStart!==undefined).flatMap(file=>(plan.files.filter(item=>item.fileId===file.fileId).length?plan.files.filter(item=>item.fileId===file.fileId):[null]).map(evidence=>{const rows=evidence?.sampleRows?.filter(row=>Number.isInteger(row.plannedIoa))||[];return <div key={`${file.fileId}-${evidence?.sheetName||''}`}><h3>{source.name} · {file.name}{evidence?.sheetName?` · ${evidence.sheetName}`:''}</h3>{rows.length?<div className="ps-map-table"><table><thead><tr><th>行号</th><th>来源候选 IOA</th>{plan.ready&&<th>生成草稿 IOA</th>}<th>来源</th><th>原始行内容</th></tr></thead><tbody>{rows.map(row=><tr key={row.row}><td>{row.row}</td><td>{row.plannedIoa}</td>{plan.ready&&<td>{row.resultIoa??'未返回'}</td>}<td>{row.ioaSource==='sequence'?'顺序编号':row.ioaSource==='column_offset'?'原列＋偏移':row.ioaSource==='sequence_review'?'核对后顺序编号':'点表或默认值'}</td><td>{row.cells?.join(' / ')}</td></tr>)}</tbody></table></div>:<p>未返回可展示的地址样例，请重新检查点表。</p>}{Number.isInteger(evidence?.excludedRows)&&evidence.excludedRows>0&&<p>有 {evidence.excludedRows} 行因结束行设置或表尾识别未导入；请核对它们不是需要采集的点。</p>}</div>;})))}</details>}
        {plan?.issues.length>0&&<section className="ps-issues" aria-label="需要补充的配置"><h2>补充这些信息后继续</h2><p>共发现 {plan.issueCount} 条检查记录。同一行可能涉及多项检查，不等于需要逐条修改的点位数量。{plan.issuesTruncated?`以下仅展示 ${plan.issues.length} 条记录；每组数量也仅为当前展示的记录数。`:''}</p>{dirty&&<p>资料已修改，以下仍是上次检查的结果；请重新检查以更新。</p>}{groupPlanIssues(plan.issues).map(({issue,items},n)=>{const source=data.sources.find(s=>s.channelId===issue.channelId),file=source?.files.find(f=>f.fileId===issue.fileId),label=`${source?.name||''}${file?` · ${file.name}`:''}`;return <div key={n}>{items.length===1?<p>{label}{issue.row>0?` · 第 ${issue.row} 行`:''}：{issueMessage(issue,business)}</p>:<details><summary>{label}：{issueMessage(issue,business)}（{items.length} 条，展开查看行号）</summary><ul>{items.map((item,i)=><li key={i}>{item.row>0?`第 ${item.row} 行`:'未指定行号'}</li>)}</ul></details>}{adviceForIssue(issue,business)&&<p className="ps-issue-advice">{adviceForIssue(issue,business)}</p>}{source&&<button type="button" onClick={()=>locateSource(source.channelId)}>定位到装置配置</button>}{issue.resolutionKey&&issue.code!=='AUTO_IDENTITY_REVIEW'&&<select aria-label={`处理差异 ${n+1}`} value={data.resolutions[issue.resolutionKey]||''} disabled={disabled} onChange={e=>resolve(issue.resolutionKey,e.target.value)}><option value="">请选择处理方式</option>{issue.code==='SOURCE_REMOVED'?<option value="retain">保留已有配置</option>:issue.code==='SOURCE_BASELINE_REQUIRED'?<option value="keep_manual">已核对，保留原点并建立来源基线</option>:issue.code==='STATE_SEMANTICS_REVIEW'?<option value="keep_manual">已核对并保留状态含义</option>:<><option value="keep_manual">保留人工配置</option><option value="use_source">采用此次来源配置</option></>}</select>}</div>;})}{(plan.identityReviews||[]).map(review=><AutomaticIdentityReview key={review.resolutionKey} review={review} disabled={disabled||(plan.localReimport?plan.inputSignature!==JSON.stringify({...data,resolutions:{}}):dirty)} onConfirm={resolve}/>)}{plan.issuesTruncated&&<p>其余问题将在本批修正后继续显示。</p>}</section>}
        {!sharedAcquisition&&<p className="ps-message">新接入点默认不留史；请在“留史点选择”中手动选择，保存并发布后生效。已有人工策略保持不变。</p>}
        {!sharedAcquisition&&<div className="ps-footer" role="group" aria-label="页面底部操作"><p>保存与生成只修改草稿。发布前可检查连接参数、点位和画面。</p><button className="ps-primary" type="submit" disabled={disabled||!data.sources.length||!name.trim()}>{busy?'处理中…':'检查并生成工程'}</button></div>}
      </form>}
    </>}
    {message&&!sharedAcquisition&&<p className={failure?'ps-message ps-error':'ps-message'} role={failure?'alert':'status'}>{message}</p>}
    </div>
  </div></>;
}
