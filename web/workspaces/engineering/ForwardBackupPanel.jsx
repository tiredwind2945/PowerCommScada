import {randomUuid} from '../../shared/crypto/browser-crypto.mjs';
import React, {useEffect,useRef,useState} from 'react';
import {createScadaRequester,ScadaApiError} from '../../shared/http/scada-http.mjs';
import {clearPendingWrite,readPendingWrite,rememberPendingWrite,unknownWriteStatus,withPendingWriteLock} from '../../features/project/pending-write.mjs';
import {Dialog,Icon} from '../../shared/ui/engineering-ui.jsx';
import {createLocalForwardClient,MAXIMUM_LOCAL_BACKUP_BYTES} from '../../features/project/local-forward-client.mjs';
import {beginLocalForwardOperation} from '../../features/project/local-forward-operation.mjs';
import {BackupTabs} from './BackupTabs.jsx';
import './forward-backup.css';

const validId=value=>typeof value==='string'&&/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
const validVersion=value=>typeof value==='string'&&/^[1-9][0-9]{0,19}$/.test(value)&&BigInt(value)<18446744073709551615n;
const badEvidence=()=>Object.assign(new ScadaApiError(502,'服务返回的数据无法核验，请查询原操作。'),{invalidEvidence:true});
const backupTime=value=>{const time=new Date(value);return Number.isNaN(time.getTime())?value:new Intl.DateTimeFormat('zh-CN',{year:'numeric',month:'2-digit',day:'2-digit',hour:'2-digit',minute:'2-digit',hour12:false}).format(time);};
const localRebuildKey='powercomm.configuration:local-rebuild';

function projectBackupScope({auxiliary,actorId,projectId,revisionId}) {
  const namespace=auxiliary?'auxiliary-restore':'forward-import';
  const scope=auxiliary?projectId:`${projectId}:${revisionId}`;
  return {key:`${namespace}:${actorId||''}:${scope}`,lock:`${namespace}:${scope}`};
}

export function hasPendingProjectBackup(context) {
  try{return !!readPendingWrite(projectBackupScope(context).key);}
  catch{return true;}
}

export function ForwardBackupPanel(props) {
  return props.localForward?<LocalForwardBackupPanel {...props}/>:<ProjectConfigurationBackupPanel {...props}/>;
}

function BackupFeedback({busy,message,failure}) {
  if(busy)return <p className="ps-backup-notice" role="status">正在处理，请稍候…</p>;
  if(!message)return null;
  return <p className={failure?'ps-backup-notice is-error':'ps-backup-notice'} role={failure?'alert':'status'}>{message}</p>;
}

function LocalForwardBackupPanel({csrfToken,disabled,rebuildDisabled,dirty,onPendingChange,onOpenChange,onImported,expectedGeneration,backupOnly,notice,localSettings}) {
  const [open,setOpen]=useState(false),[busy,setBusy]=useState(false),[message,setMessage]=useState(''),[failure,setFailure]=useState(false);
  const [archive,setArchive]=useState(null),[preview,setPreview]=useState(null),[generation,setGeneration]=useState(null),[fileName,setFileName]=useState(''),[unknown,setUnknown]=useState(false);
  const [view,setView]=useState('advanced'),[clearSnapshot,setClearSnapshot]=useState(null),[confirmation,setConfirmation]=useState('');
  const [rebuildRecord,setRebuildRecord]=useState(null),[taskTab,setTaskTab]=useState('export');
  const alive=useRef(true),busyRef=useRef(false);
  const client=useRef(null);if(!client.current)client.current=createLocalForwardClient({csrfToken,isCurrent:()=>alive.current});
  useEffect(()=>()=>{alive.current=false;},[]);
  useEffect(()=>{
    try {
      const record=readPendingWrite(localRebuildKey);
      if(record){setTaskTab('rebuild');setRebuildRecord(record);setUnknown(true);setOpen(true);setView('clear');setMessage('请查询原重建操作。');}
    } catch(error){setTaskTab('rebuild');setFailure(true);setMessage(error.message);}
  },[]);
  useEffect(()=>{onPendingChange?.(busy||unknown);},[busy,unknown,onPendingChange]);
  useEffect(()=>{onOpenChange?.(open);},[open,onOpenChange]);
  useEffect(()=>()=>{onOpenChange?.(false);},[onOpenChange]);
  async function task(tab,fn){if(busyRef.current)return;busyRef.current=true;setTaskTab(tab);setBusy(true);setFailure(false);setMessage('');try{await fn();}catch(error){if(alive.current){setFailure(true);setMessage(error.saved?(error.unknown?'配置已保存，运行状态待核验。':`配置已保存、未运行：${error.message}`):error.message||'操作未完成。');if(error.unknown)setUnknown(true);}}finally{busyRef.current=false;if(alive.current)setBusy(false);}}
  async function download(){await task('export',async()=>{const blob=await client.current.backup();const url=URL.createObjectURL(blob);const link=document.createElement('a');link.href=url;link.download='forward-config.zip';link.click();setTimeout(()=>URL.revokeObjectURL(url),1000);setMessage('配置已导出。');});}
  async function chooseFile(file){await task('restore',async()=>{
    setArchive(null);setPreview(null);setFileName('');setGeneration(null);
    if(!file)return;if(file.size<=0||file.size>MAXIMUM_LOCAL_BACKUP_BYTES)throw Error('请选择配置内容不超过 192 MiB 的备份压缩包。');
    const current=await client.current.directory();const result=await client.current.previewBackup(file);
    setArchive(file);setPreview(result);setGeneration(current.generation);setFileName(file.name);
  });}
  async function restore(){await task('restore',async()=>{
    const releaseOperation=beginLocalForwardOperation('正在恢复并生效');
    try{const receipt=await client.current.restoreBackup(archive,generation,preview);
      setArchive(null);setPreview(null);setFileName('');setGeneration(null);await onImported?.(receipt);
      setMessage(receipt.code==='RECOVERED'?'当前配置与备份一致，请核对运行状态。':'配置已恢复，请核对运行状态。');
    }finally{releaseOperation();}
  });}
  async function reconcile(){await task('restore',async()=>{await client.current.read();await client.current.status();setUnknown(false);setArchive(null);setPreview(null);setFileName('');setClearSnapshot(null);setConfirmation('');await onImported?.({});if(view==='clear')setView('advanced');setMessage('已重新读取当前配置和运行状态，请核对后再操作。');});}
  async function prepareClear(){await task('rebuild',async()=>{
    const current=await client.current.read();
    if(current.generation!==expectedGeneration)throw Error('配置已变化，请关闭窗口并刷新后重新操作。');
    setClearSnapshot(current);setConfirmation('');setView('clear');setOpen(true);
  });}
  async function clearConfiguration(){await task('rebuild',async()=>{
    if(!clearSnapshot||confirmation!=='重建工程')return;
    await withPendingWriteLock(localRebuildKey,async()=>{
      const record={operationId:randomUuid(),expectedGeneration:clearSnapshot.generation,instanceId:clearSnapshot.instanceId};
      rememberPendingWrite(localRebuildKey,record);
      setRebuildRecord(record);
      const releaseOperation=beginLocalForwardOperation('正在重建工程');
      try {
        try {await client.current.rebuild(record);}
        catch(error){
          const authorizationUncertain=[401,403].includes(error.status)
            && !['AUTH_CSRF_REJECTED','AUTH_ORIGIN_REJECTED'].includes(error.code);
          if(error.saved||unknownWriteStatus(error)||error.code==='INVALID_RESPONSE'||authorizationUncertain) {
            setUnknown(true);
          } else {
            clearPendingWrite(localRebuildKey,record);
            setRebuildRecord(null);
            throw error;
          }
        }
        await finishRebuild(record);
      } finally {releaseOperation();}
    });
  });}
  async function finishRebuild(record) {
    try {await client.current.readRebuild(record);}
    catch(error){
      if(error.code==='DRAFT_NOT_FOUND'){
        clearPendingWrite(localRebuildKey,record);
        setRebuildRecord(null);setUnknown(false);
        throw Error('未找到原重建回执，请重新读取配置后核对。');
      }
      setUnknown(true);
      throw Error('重建结果尚待确认，请查询原操作。');
    }
    clearPendingWrite(localRebuildKey,record);
    window.location.replace('/engineering');
  }
  const locked=busy||disabled||dirty||unknown;
  const rebuildLocked=busy||rebuildDisabled||dirty||unknown;
  const close=()=>{if(!busy&&!unknown){setOpen(false);setView('advanced');setMessage('');setClearSnapshot(null);setConfirmation('');}};
  const rebuildEntry=<section className="ps-advanced-action" aria-label="工程重建"><div>{!backupOnly&&<h3>工程重建</h3>}<p>停止采集与转发，删除配置和草稿，返回采集配置起点。</p></div>
    <button type="button" className="eg-button ps-danger-button" disabled={rebuildLocked} onClick={()=>void prepareClear()}>重建工程</button></section>;
  const rebuildDialog=open&&view==='clear'&&<Dialog title="重建工程" onClose={close} busy={busy||unknown} footer={<>
    <button type="button" className="eg-button" disabled={busy||unknown} onClick={close}>取消</button>
    {unknown?<button type="button" className="eg-button primary" disabled={busy||!rebuildRecord}
      onClick={()=>void task('rebuild',()=>withPendingWriteLock(localRebuildKey,()=>finishRebuild(rebuildRecord)))}>查询原操作</button>
      :<button type="button" className="eg-button ps-danger-button" disabled={rebuildLocked||confirmation!=='重建工程'}
        onClick={()=>void clearConfiguration()}>确认重建</button>}
    </>}>
    <div className="ps-backup-dialog"><p>将停止现有采集和转发，删除全部采集通道、点位、转发目标、映射和草稿。需要保留配置时，请先导出 ZIP。</p>
      {clearSnapshot&&<div className="ps-backup-counts"><span>通道 <strong>{clearSnapshot.configuration.channels.length}</strong></span><span>点位 <strong>{clearSnapshot.configuration.points.length}</strong></span><span>转发目标 <strong>{clearSnapshot.configuration.destinations.length}</strong></span><span>映射 <strong>{clearSnapshot.configuration.mappings.length}</strong></span></div>}
      {!unknown&&<label className="ps-clear-confirmation">输入“重建工程”以确认<input value={confirmation} disabled={busy} onChange={event=>setConfirmation(event.target.value)} autoComplete="off"/></label>}
      {message&&<p className={failure?'ps-backup-notice is-error':'ps-backup-notice'} role={failure?'alert':'status'}>{message}</p>}</div>
  </Dialog>;
  const feedback=<BackupFeedback busy={busy} message={message} failure={failure}/>;
  if(backupOnly)return <><BackupTabs localForward notice={notice} lockedTab={busy||unknown||open?taskTab:undefined} panels={{
    export:<section className="ps-backup-section"><div className="ps-backup-section-heading"><p>导出当前生效配置。</p><button type="button" className="eg-button" disabled={locked} onClick={()=>void download()}>导出 ZIP</button></div>{taskTab==='export'&&feedback}</section>,
    restore:<section className="ps-backup-section"><p>还原会整体替换当前配置，请先核对通道和地址。</p><div className="ps-backup-file-row"><label className={`ps-backup-file-button${locked?' is-disabled':''}`}>选择 ZIP 文件<input aria-label="选择 ZIP 文件" type="file" accept=".zip,application/zip" disabled={locked} onChange={event=>{const file=event.target.files?.[0];event.target.value='';void chooseFile(file);}}/></label><span>{fileName||'配置与点表资料合计最大 192 MiB'}</span></div>
      {preview&&<div className="ps-backup-preview" aria-label="备份预检结果"><div className="ps-backup-preview-heading"><strong>备份信息</strong><span>确认后整体替换</span></div><div className="ps-backup-counts"><span>通道 <strong>{preview.counts.channels}</strong></span><span>点位 <strong>{preview.counts.points}</strong></span><span>转发目标 <strong>{preview.counts.destinations}</strong></span><span>映射 <strong>{preview.counts.mappings}</strong></span></div><p>{preview.channels.map(c=>`${c.name}（${c.address}:${c.port}）`).join('、')}{preview.counts.channels>preview.channels.length?'（仅显示前 100 个）':''}</p><p>{preview.destinations.map(d=>`${d.name}（${d.address}:${d.port}）`).join('、')}{preview.counts.destinations>preview.destinations.length?'（仅显示前 100 个）':''}</p></div>}
      {(unknown&&!rebuildRecord)||preview ? <div className="ps-backup-actions">{unknown?<button type="button" className="eg-button primary" disabled={busy} onClick={()=>void reconcile()}>读取当前配置</button>:<button type="button" className="eg-button primary" disabled={locked} onClick={()=>void restore()}>恢复并生效</button>}</div>:null}
      {taskTab==='restore'&&feedback}
    </section>,
    rebuild:<>{rebuildEntry}{!rebuildDialog&&taskTab==='rebuild'&&feedback}</>,
  }}/>{rebuildDialog}</>;
  return <><button type="button" className="eg-button ps-advanced-button" aria-label="高级配置" title="高级配置" disabled={open||(rebuildDisabled&&!unknown)} onClick={()=>setOpen(true)}><Icon name="gear"/></button>
    {open&&view==='advanced'&&<Dialog title="高级配置" onClose={close} busy={busy||unknown} footer={<button type="button" className="eg-button" disabled={busy||unknown} onClick={close}>关闭</button>}>
      <div className="ps-backup-dialog">{localSettings}{rebuildEntry}
      {dirty&&<p className="ps-backup-notice" role="status">页面有未保存的修改，请先保存并生效。</p>}{message&&<p className={failure?'ps-backup-notice is-error':'ps-backup-notice'} role={failure?'alert':'status'}>{message}</p>}</div>
    </Dialog>}
    {rebuildDialog}</>;
}

function ProjectConfigurationBackupPanel({auxiliary=false,projectId,revisionId,publishedRevisionId,actorId,csrfToken,disabled,dirty,onPendingChange,onImported,onApplyRestored,onPrepareLegacyRestore,notice,rebuild,rebuildPending,restoreProgress,restoreRunning}) {
  const [pending,setPending]=useState(null),[busy,setBusy]=useState(false),[message,setMessage]=useState(''),[failure,setFailure]=useState(false);
  const [preview,setPreview]=useState(null),[zip,setZip]=useState(''),[nodeMap,setNodeMap]=useState({}),[fileName,setFileName]=useState('');
  const [taskTab,setTaskTab]=useState('export');
  const alive=useRef(true), busyRef=useRef(false);
  const targetRevision=auxiliary ? publishedRevisionId : revisionId;
  const canRestore=auxiliary||(!publishedRevisionId&&!!targetRevision);
  const basePath='/api/v1/engineering/'+(auxiliary?'auxiliary-backup':'forward-backup');
  const archiveLimitMiB=auxiliary?140:64;
  const {key,lock}=projectBackupScope({auxiliary,projectId,actorId,revisionId:targetRevision});
  useEffect(()=>{alive.current=true;return ()=>{alive.current=false;};},[]);
  useEffect(()=>{try{setPending(readPendingWrite(key));}catch{setPending({corrupt:true});}},[key]);
  useEffect(()=>{onPendingChange?.(busy||!!pending);},[busy,pending,onPendingChange]);
  const request=createScadaRequester(undefined,{timeoutMs:240000});
  const query=new URLSearchParams({projectId});
  const checkReceipt=(r,operationId)=>{
    if(r?.schemaVersion!=='1'||r.projectId!==projectId||r.revisionId!==(auxiliary?operationId:revisionId)||r.operationId!==operationId
      ||r.action!==(auxiliary?'initialize':'forwardImport')||!validVersion(r.setupRowVersion)||!validVersion(r.revisionRowVersion)||!/^[a-f0-9]{64}$/.test(r.requestSha256))throw badEvidence();
    return r;
  };
  async function task(tab,fn){if(busyRef.current)return;busyRef.current=true;setTaskTab(tab);setBusy(true);setMessage('');setFailure(false);try{await fn();}catch(error){if(alive.current){setFailure(true);setMessage(error.message||'操作未完成，请重新核对。');}}finally{busyRef.current=false;if(alive.current)setBusy(false);}}
  async function download(){await task('export',async()=>{
    if(!publishedRevisionId)return;
    const response=await fetch(basePath+'?'+new URLSearchParams({projectId,revisionId:publishedRevisionId}),{credentials:'same-origin',cache:'no-store'});
    if(!response.ok){let data={};try{data=await response.json();}catch{}throw Error(data.message||'导出未完成，请重新核对权限和配置。');}
    if(!response.headers.get('content-type')?.toLowerCase().startsWith('application/zip'))throw Error('导出内容无法核验。');
    const blob=await response.blob();if(!alive.current)return;const url=URL.createObjectURL(blob);const link=document.createElement('a');link.href=url;link.download=auxiliary?`辅控工程-${projectId}-${publishedRevisionId}.zip`:'forward-configuration.zip';link.click();setTimeout(()=>URL.revokeObjectURL(url),1000);setMessage('配置已导出。');
  });}
  async function chooseFile(file){await task('restore',async()=>{
    setPreview(null);setZip('');setNodeMap({});setFileName('');if(!file)return;
    if(file.size<=0||file.size>archiveLimitMiB*1024*1024)throw Error(`请选择不超过 ${archiveLimitMiB} MiB 的备份压缩包。`);
    const bytes=new Uint8Array(await file.arrayBuffer());let binary='';for(let i=0;i<bytes.length;i+=16384)binary+=String.fromCharCode(...bytes.subarray(i,i+16384));const encoded=btoa(binary);
    const result=await request(basePath+'/preview?'+query,{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify({schemaVersion:'1',projectId,revisionId:targetRevision,zipBase64:encoded})});
    if(result?.schemaVersion!=='1'||result.projectId!==projectId||result.revisionId!==targetRevision||typeof result.sourceProject!=='string'
      ||typeof result.backupTimeUtc!=='string'||!Number.isSafeInteger(result.channelCount)||result.channelCount<0||!Number.isSafeInteger(result.pointCount)||result.pointCount<0
      ||!Array.isArray(result.sourceNodes)||!result.sourceNodes.every(validId)||!Array.isArray(result.targetNodes)||!result.targetNodes.every(validId)
      ||(auxiliary&&![result.screenCount,result.alarmCount,result.controlCount].every(n=>Number.isSafeInteger(n)&&n>=0))
      ||!Array.isArray(result.destinations)||result.destinations.some(d=>!d||!validId(d.id)||typeof d.name!=='string')||!/^[a-f0-9]{64}$/.test(result.zipSha256)
      ||!validVersion(result.projectRowVersion)
      ||(targetRevision ? !validVersion(result.revisionRowVersion)||!(validVersion(result.setupRowVersion)||(auxiliary&&result.setupRowVersion==='0'))
        : result.revisionRowVersion!=='0'||result.setupRowVersion!=='0'))throw badEvidence();
    if(!alive.current)return;const mapping={};for(const node of result.sourceNodes){if(result.targetNodes.includes(node))mapping[node]=node;else if(result.targetNodes.length===1)mapping[node]=result.targetNodes[0];}
    setZip(encoded);setPreview(result);setNodeMap(mapping);setFileName(file.name);
  });}
  async function applyResult(record,result){
    if(auxiliary&&record.applyAfterRestore===true){
      if(!alive.current)return;
      try{await onImported(result,{baseRevisionId:record.revisionId});}
      catch(error){
        if(error.restoreSuperseded){
          clearPendingWrite(key,record);
          if(alive.current){setPending(null);setPreview(null);setZip('');setFileName('');}
        }
        throw error;
      }
      if(!alive.current)return;
      clearPendingWrite(key,record);
      onApplyRestored(result,record.revisionId);
      setPending(null);setPreview(null);setZip('');setFileName('');
      return;
    }
    clearPendingWrite(key,record);if(alive.current){setPending(null);setPreview(null);setZip('');setFileName('');setMessage('配置已还原，请核对后发布。');
      try{await onImported?.(result);}catch{if(alive.current){setFailure(true);setMessage('导入已提交，但页面刷新失败，请重新读取后检查。');}}}
  }
  async function readReceipt(record){
    return checkReceipt(await request('/api/v1/engineering/operation?'+new URLSearchParams({projectId,operationId:record.operationId})),record.operationId);
  }
  async function lookup(){await task('restore',()=>withPendingWriteLock(lock,async()=>{const record=readPendingWrite(key);if(!record||record.corrupt||!validId(record.operationId)||(!(auxiliary&&record.revisionId==='')&&!validId(record.revisionId))||(!auxiliary&&record.revisionId!==targetRevision))throw Error('待核查记录无效，请联系管理员处理。');await applyResult(record,await readReceipt(record));}));}
  async function submit(){await task('restore',()=>withPendingWriteLock(lock,async()=>{
    if(readPendingWrite(key))throw Error('已有待核查的导入，请先查询原操作。');
    if(!preview||!zip||preview.sourceNodes.some(n=>!preview.targetNodes.includes(nodeMap[n])))throw Error('请为每个来源节点选择目标节点。');
    const record={operationId:(auxiliary?'restore-':'import-')+randomUuid(),revisionId:targetRevision,...(auxiliary?{applyAfterRestore:true}:{})};rememberPendingWrite(key,record);setPending(record);
    let result;
    try{result=checkReceipt(await request(basePath+'/import?'+query,{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify({schemaVersion:'1',projectId,revisionId:targetRevision,operationId:record.operationId,expectedProjectRowVersion:preview.projectRowVersion,expectedRevisionRowVersion:preview.revisionRowVersion,expectedSetupRowVersion:preview.setupRowVersion,zipBase64:zip,zipSha256:preview.zipSha256,nodeMap})}),record.operationId);
    }catch(error){const rejectedBeforeDispatch=['AUTH_ORIGIN_REJECTED','AUTH_CSRF_REJECTED'].includes(error.code);
      const uncertain=unknownWriteStatus(error)||error.invalidEvidence||([401,403].includes(error.status)&&!rejectedBeforeDispatch);
      if(!uncertain){clearPendingWrite(key,record);if(alive.current)setPending(null);throw error;}
      try{result=await readReceipt(record);}
      catch{throw Error(`导入结果暂未确认（操作 ${record.operationId}），请查询原操作；不会重复导入。`);}}
    await applyResult(record,result);
  }));}
  const locked=busy||disabled||dirty||!!pending;
  const feedback=<BackupFeedback busy={busy} message={message} failure={failure}/>;
  const lockedTab=rebuildPending?'rebuild':pending||restoreRunning?'restore':busy?taskTab:undefined;
  return <BackupTabs auxiliary={auxiliary} notice={notice} lockedTab={lockedTab} panels={{
    export:<section className="ps-backup-section">
          <div className="ps-backup-section-heading">
            <p>{publishedRevisionId?'导出当前已发布配置。':'当前没有已发布配置。'}</p>
            <button type="button" className="eg-button" disabled={locked||!publishedRevisionId} onClick={()=>void download()}>导出 ZIP</button>
          </div>
          {taskTab==='export'&&feedback}
        </section>,
    restore:<section className="ps-backup-section">
          <p>{auxiliary?'确认后将检查配置并下发到目标节点。':canRestore||!publishedRevisionId?'配置将在发布后生效。':'此部署仅支持向尚未发布的工程导入配置。'}</p>
          {canRestore&&<div className="ps-backup-file-row"><label className={`ps-backup-file-button${locked?' is-disabled':''}`}>选择 ZIP 文件<input aria-label="选择 ZIP 文件" type="file" accept=".zip,application/zip" disabled={locked} onChange={event=>{const file=event.target.files?.[0];event.target.value='';void chooseFile(file);}}/></label><span title={fileName||undefined}>{fileName||`最大 ${archiveLimitMiB} MiB`}</span></div>}
          {!canRestore&&!publishedRevisionId&&<div><button type="button" className="eg-button" disabled={locked} onClick={onPrepareLegacyRestore}>准备还原</button></div>}
          {pending&&<p className="ps-backup-notice" role="status">上次还原结果待核查，请查询原操作。</p>}
          {preview&&<div className="ps-backup-preview" aria-label="备份预检结果">
            <div className="ps-backup-preview-heading"><strong>备份信息</strong></div>
            <dl className="ps-backup-details"><div><dt>来源工程</dt><dd>{preview.sourceProject}</dd></div><div><dt>备份时间</dt><dd>{backupTime(preview.backupTimeUtc)}（本地时间）</dd></div></dl>
            <div className="ps-backup-counts"><span>通道 <strong>{preview.channelCount}</strong></span><span>点位 <strong>{preview.pointCount}</strong></span>{auxiliary&&<><span>位置及画面 <strong>{preview.screenCount}</strong></span><span>告警规则 <strong>{preview.alarmCount}</strong></span><span>控制目标 <strong>{preview.controlCount}</strong></span></>}<span>转发目标 <strong>{preview.destinations.length}</strong></span></div>
            {preview.destinations.length>0&&<p className="ps-backup-destinations">转发目标：{preview.destinations.map(d=>d.name).join('、')}</p>}
            {preview.sourceNodes.length>0&&<div className="ps-backup-nodes"><strong>节点对应关系</strong><p>请核对来源节点对应的目标节点。</p>{preview.sourceNodes.map(node=><label key={node}><span>{preview.sourceNodeLabels?.[node]||`来源节点 ${node}`}</span><select value={nodeMap[node]||''} disabled={locked} onChange={event=>setNodeMap({...nodeMap,[node]:event.target.value})}><option value="">请选择目标节点</option>{preview.targetNodes.map(target=><option key={target} value={target}>{target}</option>)}</select></label>)}
              {preview.targetNodes.length===0&&<p className="ps-backup-warning">当前工程没有可用的目标节点，请先配置节点。</p>}</div>}
          </div>}
          {(pending||preview)&&<div className="ps-backup-actions">
            {pending?<button type="button" className="eg-button primary" disabled={busy} onClick={()=>void lookup()}>查询原操作</button>
              :<button type="button" className="eg-button primary" disabled={locked||preview.sourceNodes.some(n=>!nodeMap[n])} onClick={()=>void submit()}>确认还原</button>}
          </div>}
          {taskTab==='restore'&&feedback}
          {restoreProgress}
        </section>,
    rebuild,
  }}/>;
}
