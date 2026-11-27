import {randomUuid} from '../../shared/crypto/browser-crypto.mjs';
import React, {useEffect,useRef,useState} from 'react';
import {createScadaRequester,ScadaApiError} from '../../shared/http/scada-http.mjs';
import {clearPendingWrite,readPendingWrite,rememberPendingWrite,unknownWriteStatus,withPendingWriteLock} from '../../features/project/pending-write.mjs';
import {Dialog,Icon} from '../../shared/ui/engineering-ui.jsx';
import {createLocalForwardClient} from '../../features/project/local-forward-client.mjs';
import {beginLocalForwardOperation} from '../../features/project/local-forward-operation.mjs';
import './forward-backup.css';

const validId=value=>typeof value==='string'&&/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
const validVersion=value=>typeof value==='string'&&/^[1-9][0-9]{0,19}$/.test(value)&&BigInt(value)<18446744073709551615n;
const badEvidence=()=>Object.assign(new ScadaApiError(502,'服务返回的数据无法核验，请查询原操作。'),{invalidEvidence:true});
const backupTime=value=>{const time=new Date(value);return Number.isNaN(time.getTime())?value:new Intl.DateTimeFormat('zh-CN',{year:'numeric',month:'2-digit',day:'2-digit',hour:'2-digit',minute:'2-digit',hour12:false}).format(time);};

export function ForwardBackupPanel(props) {
  return props.localForward?<LocalForwardBackupPanel {...props}/>:<ProjectConfigurationBackupPanel {...props}/>;
}

function LocalForwardBackupPanel({csrfToken,disabled,dirty,onPendingChange,onOpenChange,onImported,expectedGeneration,initialOpen=false,onInitialOpenConsumed}) {
  const [open,setOpen]=useState(initialOpen),[busy,setBusy]=useState(false),[message,setMessage]=useState(''),[failure,setFailure]=useState(false);
  const [archive,setArchive]=useState(null),[preview,setPreview]=useState(null),[generation,setGeneration]=useState(null),[fileName,setFileName]=useState(''),[unknown,setUnknown]=useState(false);
  const [view,setView]=useState(initialOpen?'backup':'advanced'),[clearSnapshot,setClearSnapshot]=useState(null),[confirmation,setConfirmation]=useState('');
  const alive=useRef(true),busyRef=useRef(false);
  const client=useRef(null);if(!client.current)client.current=createLocalForwardClient({csrfToken,isCurrent:()=>alive.current});
  useEffect(()=>()=>{alive.current=false;},[]);
  useEffect(()=>{if(initialOpen)onInitialOpenConsumed?.();},[]);
  useEffect(()=>{onPendingChange?.(busy||unknown);},[busy,unknown,onPendingChange]);
  useEffect(()=>{onOpenChange?.(open);},[open,onOpenChange]);
  useEffect(()=>()=>{onOpenChange?.(false);},[onOpenChange]);
  async function task(fn){if(busyRef.current)return;busyRef.current=true;setBusy(true);setFailure(false);setMessage('');try{await fn();}catch(error){if(alive.current){setFailure(true);setMessage(error.saved?(error.unknown?'配置已保存，运行状态待核验。':`配置已保存、未运行：${error.message}`):error.message||'操作未完成。');if(error.unknown)setUnknown(true);}}finally{busyRef.current=false;if(alive.current)setBusy(false);}}
  async function download(){await task(async()=>{const blob=await client.current.backup();const url=URL.createObjectURL(blob);const link=document.createElement('a');link.href=url;link.download='forward-config.zip';link.click();setTimeout(()=>URL.revokeObjectURL(url),1000);setMessage('配置已导出。');});}
  async function chooseFile(file){await task(async()=>{
    setArchive(null);setPreview(null);setFileName('');setGeneration(null);
    if(!file)return;if(file.size<=0||file.size>64*1024*1024)throw Error('请选择不超过 64 MiB 的备份压缩包。');
    const current=await client.current.read();const result=await client.current.previewBackup(file);
    const cfg=result.configuration;if(!cfg||!['channels','points','destinations','mappings'].every(key=>Array.isArray(cfg[key])))throw Error('备份预览无法核验。');
    setArchive(file);setPreview(cfg);setGeneration(current.generation);setFileName(file.name);
  });}
  async function restore(){await task(async()=>{
    const releaseOperation=beginLocalForwardOperation('正在恢复并生效');
    try{const receipt=await client.current.restoreBackup(archive,generation,preview);
      setArchive(null);setPreview(null);setFileName('');setGeneration(null);await onImported?.(receipt);
      setMessage(receipt.code==='RECOVERED'?'当前配置与备份一致，请核对运行状态。':'配置已恢复，请核对运行状态。');
    }finally{releaseOperation();}
  });}
  async function reconcile(){await task(async()=>{await client.current.read();await client.current.status();setUnknown(false);setArchive(null);setPreview(null);setFileName('');setClearSnapshot(null);setConfirmation('');await onImported?.({});if(view==='clear')setView('advanced');setMessage('已重新读取当前配置和运行状态，请核对后再操作。');});}
  async function prepareClear(){await task(async()=>{
    const current=await client.current.read();
    if(current.generation!==expectedGeneration)throw Error('配置已变化，请关闭窗口并刷新后重新操作。');
    setClearSnapshot(current);setConfirmation('');setView('clear');
  });}
  async function clearConfiguration(){await task(async()=>{
    if(!clearSnapshot||confirmation!=='清空')return;
    const releaseOperation=beginLocalForwardOperation('正在清空配置');
    try {
      const receipt=await client.current.saveAndPublish({schemaVersion:1,channels:[],points:[],destinations:[],mappings:[]},clearSnapshot.generation);
      setClearSnapshot(null);setConfirmation('');await onImported?.({...receipt,cleared:true});
      setMessage(['running','degraded'].includes(receipt.runtimeState)?'所有配置已清空并生效。':'配置已清空，请核对运行状态。');setView('advanced');
    } catch(error) {
      if(error.saved){setClearSnapshot(null);setConfirmation('');await onImported?.({cleared:true});if(!error.unknown)setView('advanced');}
      throw error;
    } finally {releaseOperation();}
  });}
  const locked=busy||disabled||dirty||unknown;
  const close=()=>{if(!busy&&!unknown){setOpen(false);setView('advanced');setMessage('');setClearSnapshot(null);setConfirmation('');}};
  return <><button type="button" className="eg-button ps-advanced-button" aria-label="高级配置" title="高级配置" disabled={open||(disabled&&!unknown)} onClick={()=>setOpen(true)}><Icon name="gear"/></button>
    {open&&view==='advanced'&&<Dialog title="高级配置" onClose={close} busy={busy||unknown} footer={<button type="button" className="eg-button" disabled={busy||unknown} onClick={close}>关闭</button>}>
      <div className="ps-backup-dialog"><section className="ps-advanced-action"><div><h3>备份和导入</h3><p>导出配置备份或从备份恢复。</p></div><button type="button" className="eg-button" disabled={locked} onClick={()=>{setMessage('');setView('backup');}}>备份和导入</button></section>
      <section className="ps-advanced-action"><div><h3>清空所有配置</h3><p>清除采集通道、点位、转发目标和映射，并停止现有采集与转发。</p></div><button type="button" className="eg-button ps-danger-button" disabled={locked} onClick={()=>void prepareClear()}>清空所有配置</button></section>
      {dirty&&<p className="ps-backup-notice" role="status">页面有未保存的修改，请先保存并生效。</p>}{message&&<p className={failure?'ps-backup-notice is-error':'ps-backup-notice'} role={failure?'alert':'status'}>{message}</p>}</div>
    </Dialog>}
    {open&&view==='clear'&&<Dialog title="清空所有配置" onClose={close} busy={busy||unknown} footer={<><button type="button" className="eg-button" disabled={busy||unknown} onClick={()=>{setView('advanced');setClearSnapshot(null);setConfirmation('');setMessage('');}}>取消</button>{unknown?<button type="button" className="eg-button primary" disabled={busy} onClick={()=>void reconcile()}>读取当前配置</button>:<button type="button" className="eg-button ps-danger-button" disabled={locked||confirmation!=='清空'} onClick={()=>void clearConfiguration()}>确认清空并生效</button>}</>}>
      <div className="ps-backup-dialog"><p>此操作将清空当前全部采集通道、点位、转发目标和映射，并停止现有采集与转发。建议先导出备份。</p>
      {clearSnapshot&&<div className="ps-backup-counts"><span>通道 <strong>{clearSnapshot.configuration.channels.length}</strong></span><span>点位 <strong>{clearSnapshot.configuration.points.length}</strong></span><span>转发目标 <strong>{clearSnapshot.configuration.destinations.length}</strong></span><span>映射 <strong>{clearSnapshot.configuration.mappings.length}</strong></span></div>}
      {!unknown&&<label className="ps-clear-confirmation">输入“清空”以确认<input value={confirmation} disabled={busy} onChange={event=>setConfirmation(event.target.value)} autoComplete="off"/></label>}
      {message&&<p className={failure?'ps-backup-notice is-error':'ps-backup-notice'} role={failure?'alert':'status'}>{message}</p>}</div>
    </Dialog>}
    {open&&view==='backup'&&<Dialog title="备份和导入" onClose={close} busy={busy||unknown} footer={<><span className="ps-backup-footer-note">恢复会整体替换当前配置。</span><button type="button" className="eg-button" disabled={busy||unknown} onClick={()=>{setView('advanced');setMessage('');}}>返回</button>{unknown?<button type="button" className="eg-button primary" disabled={busy} onClick={()=>void reconcile()}>读取当前配置</button>:preview&&<button type="button" className="eg-button primary" disabled={locked} onClick={()=>void restore()}>恢复并生效</button>}</>}>
      <div className="ps-backup-dialog"><p className="ps-backup-intro">导出未加密的 ZIP 配置备份，或恢复本机配置。</p>
        {dirty&&<p className="ps-backup-notice" role="status">页面有未保存的修改，请先保存并生效。</p>}
        <section className="ps-backup-section"><div><h3>导出配置</h3><p>导出当前已保存的配置。</p></div><div className="ps-backup-export-row"><button type="button" className="eg-button" disabled={locked} onClick={()=>void download()}>导出 ZIP</button></div></section>
        <section className="ps-backup-section"><div><h3>恢复配置</h3><p>恢复前请核对通道和地址。</p></div><div className="ps-backup-file-row"><label className={`ps-backup-file-button${locked?' is-disabled':''}`}>选择 ZIP 文件<input aria-label="选择 ZIP 文件" type="file" accept=".zip,application/zip" disabled={locked} onChange={event=>{const file=event.target.files?.[0];event.target.value='';void chooseFile(file);}}/></label><span>{fileName||'尚未选择文件，最大 64 MiB'}</span></div>
          {preview&&<div className="ps-backup-preview" aria-label="备份预检结果"><div className="ps-backup-preview-heading"><strong>备份信息</strong><span>确认后整体替换</span></div><div className="ps-backup-counts"><span>通道 <strong>{preview.channels.length}</strong></span><span>点位 <strong>{preview.points.length}</strong></span><span>转发目标 <strong>{preview.destinations.length}</strong></span><span>映射 <strong>{preview.mappings.length}</strong></span></div><p>{preview.channels.map(c=>`${c.name}（${c.address}:${c.port}）`).join('、')}</p><p>{preview.destinations.map(d=>`${d.name}（${d.address}:${d.port}）`).join('、')}</p></div>}
        </section>{busy&&<p className="ps-backup-notice" role="status">正在处理，请稍候…</p>}{message&&<p className={failure?'ps-backup-notice is-error':'ps-backup-notice'} role={failure?'alert':'status'}>{message}</p>}</div>
    </Dialog>}</>;
}

function ProjectConfigurationBackupPanel({auxiliary=false,projectId,revisionId,publishedRevisionId,actorId,csrfToken,disabled,dirty,onPendingChange,onOpenChange,onImported,initialOpen=false,onInitialOpenConsumed}) {
  const [open,setOpen]=useState(initialOpen),[pending,setPending]=useState(null),[busy,setBusy]=useState(false),[message,setMessage]=useState(''),[failure,setFailure]=useState(false);
  const [preview,setPreview]=useState(null),[zip,setZip]=useState(''),[nodeMap,setNodeMap]=useState({}),[fileName,setFileName]=useState('');
  const [selected,setSelected]=useState(revisionId||publishedRevisionId||'');
  const alive=useRef(true), busyRef=useRef(false);
  const targetRevision=revisionId || (auxiliary ? publishedRevisionId : '');
  const basePath='/api/v1/engineering/'+(auxiliary?'auxiliary-backup':'forward-backup');
  const namespace=auxiliary?'auxiliary-restore':'forward-import';
  const archiveLimitMiB=auxiliary?140:64;
  const title=auxiliary?'工程备份与还原':'配置备份与导入';
  const scope=auxiliary?projectId:`${projectId}:${targetRevision}`;
  const key=`${namespace}:${actorId||''}:${scope}`,lock=`${namespace}:${scope}`;
  useEffect(()=>{alive.current=true;return ()=>{alive.current=false;};},[]);
  useEffect(()=>{if(auxiliary)onOpenChange?.(open);return ()=>{if(auxiliary)onOpenChange?.(false);};},[auxiliary,open,onOpenChange]);
  useEffect(()=>{if(initialOpen)onInitialOpenConsumed?.();},[]);
  useEffect(()=>{try{setPending(readPendingWrite(key));}catch{setPending({corrupt:true});}},[key]);
  useEffect(()=>{onPendingChange?.(busy||!!pending);},[busy,pending,onPendingChange]);
  const request=createScadaRequester(undefined,{timeoutMs:240000});
  const query=new URLSearchParams({projectId});
  const checkReceipt=(r,operationId)=>{
    if(r?.schemaVersion!=='1'||r.projectId!==projectId||r.revisionId!==(auxiliary?operationId:revisionId)||r.operationId!==operationId
      ||r.action!==(auxiliary?'initialize':'forwardImport')||!validVersion(r.setupRowVersion)||!validVersion(r.revisionRowVersion)||!/^[a-f0-9]{64}$/.test(r.requestSha256))throw badEvidence();
    return r;
  };
  async function task(fn){if(busyRef.current)return;busyRef.current=true;setBusy(true);setMessage('');setFailure(false);try{await fn();}catch(error){if(alive.current){setFailure(true);setMessage(error.message||'操作未完成，请重新核对。');}}finally{busyRef.current=false;if(alive.current)setBusy(false);}}
  async function download(){await task(async()=>{
    if(dirty)throw Error('页面有未保存的修改，请先保存草稿。');
    const response=await fetch(basePath+'?'+new URLSearchParams({projectId,revisionId:selected}),{credentials:'same-origin',cache:'no-store'});
    if(!response.ok){let data={};try{data=await response.json();}catch{}throw Error(data.message||'导出未完成，请重新核对权限和配置。');}
    if(!response.headers.get('content-type')?.toLowerCase().startsWith('application/zip'))throw Error('导出内容无法核验。');
    const blob=await response.blob();if(!alive.current)return;const url=URL.createObjectURL(blob);const link=document.createElement('a');link.href=url;link.download=auxiliary?`辅控工程-${projectId}-${selected}.zip`:'forward-configuration.zip';link.click();setTimeout(()=>URL.revokeObjectURL(url),1000);setMessage('配置已导出。');
  });}
  async function chooseFile(file){await task(async()=>{
    setPreview(null);setZip('');setNodeMap({});setFileName('');if(!file)return;
    if(file.size<=0||file.size>archiveLimitMiB*1024*1024)throw Error(`请选择不超过 ${archiveLimitMiB} MiB 的备份压缩包。`);
    const bytes=new Uint8Array(await file.arrayBuffer());let binary='';for(let i=0;i<bytes.length;i+=16384)binary+=String.fromCharCode(...bytes.subarray(i,i+16384));const encoded=btoa(binary);
    const result=await request(basePath+'/preview?'+query,{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify({schemaVersion:'1',projectId,revisionId:targetRevision,zipBase64:encoded})});
    if(result?.schemaVersion!=='1'||result.projectId!==projectId||result.revisionId!==targetRevision||typeof result.sourceProject!=='string'
      ||typeof result.backupTimeUtc!=='string'||!Number.isSafeInteger(result.channelCount)||result.channelCount<0||!Number.isSafeInteger(result.pointCount)||result.pointCount<0
      ||!Array.isArray(result.sourceNodes)||!result.sourceNodes.every(validId)||!Array.isArray(result.targetNodes)||!result.targetNodes.every(validId)
      ||(auxiliary&&![result.screenCount,result.alarmCount,result.controlCount].every(n=>Number.isSafeInteger(n)&&n>=0))
      ||!Array.isArray(result.destinations)||result.destinations.some(d=>!d||!validId(d.id)||typeof d.name!=='string')||!/^[a-f0-9]{64}$/.test(result.zipSha256)
      ||![result.projectRowVersion,result.revisionRowVersion].every(validVersion)||!(validVersion(result.setupRowVersion)||(auxiliary&&result.setupRowVersion==='0')))throw badEvidence();
    if(!alive.current)return;const mapping={};for(const node of result.sourceNodes){if(result.targetNodes.includes(node))mapping[node]=node;else if(result.targetNodes.length===1)mapping[node]=result.targetNodes[0];}
    setZip(encoded);setPreview(result);setNodeMap(mapping);setFileName(file.name);
  });}
  async function applyResult(record,result){
    clearPendingWrite(key,record);if(alive.current){setPending(null);setPreview(null);setZip('');setFileName('');setMessage(auxiliary?'工程已还原到新草稿，请核对后发布。':'已导入，待检查与发布。请核对现场地址和节点。');
      try{await onImported?.(result);}catch{if(alive.current){setFailure(true);setMessage('导入已提交，但页面刷新失败，请重新读取后检查。');}}}
  }
  async function finish(record){
    const result=checkReceipt(await request('/api/v1/engineering/operation?'+new URLSearchParams({projectId,operationId:record.operationId})),record.operationId);
    await applyResult(record,result);
  }
  async function lookup(){await task(()=>withPendingWriteLock(lock,async()=>{const record=readPendingWrite(key);if(!record||record.corrupt||!validId(record.operationId)||!validId(record.revisionId)||(!auxiliary&&record.revisionId!==targetRevision))throw Error('待核查记录无效，请联系管理员处理。');await finish(record);}));}
  async function submit(){await task(()=>withPendingWriteLock(lock,async()=>{
    if(readPendingWrite(key))throw Error('已有待核查的导入，请先查询原操作。');
    if(!preview||!zip||preview.sourceNodes.some(n=>!preview.targetNodes.includes(nodeMap[n])))throw Error('请为每个来源节点选择目标节点。');
    const record={operationId:(auxiliary?'restore-':'import-')+randomUuid(),revisionId:targetRevision};rememberPendingWrite(key,record);setPending(record);
    try{const result=checkReceipt(await request(basePath+'/import?'+query,{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify({schemaVersion:'1',projectId,revisionId:targetRevision,operationId:record.operationId,expectedProjectRowVersion:preview.projectRowVersion,expectedRevisionRowVersion:preview.revisionRowVersion,expectedSetupRowVersion:preview.setupRowVersion,zipBase64:zip,zipSha256:preview.zipSha256,nodeMap})}),record.operationId);
      await applyResult(record,result);
    }catch(error){const rejectedBeforeDispatch=['AUTH_ORIGIN_REJECTED','AUTH_CSRF_REJECTED'].includes(error.code);
      const uncertain=unknownWriteStatus(error)||error.invalidEvidence||([401,403].includes(error.status)&&!rejectedBeforeDispatch);
      if(!uncertain){clearPendingWrite(key,record);if(alive.current)setPending(null);throw error;}
      try{await finish(record);}catch{throw Error(`导入结果暂未确认（操作 ${record.operationId}），请查询原操作；不会重复导入。`);}}
  }));}
  const close=()=>{if(!busy)setOpen(false);};
  const locked=busy||disabled||dirty||!!pending;
  return <>
    <button type="button" className="eg-button" disabled={disabled&&!pending} onClick={()=>setOpen(true)}>{pending?'核查导入结果':title}</button>
    {open&&<Dialog title={title} onClose={close} busy={busy} footer={<>
      <span className="ps-backup-footer-note">导入后需检查地址和节点，再发布生效。</span>
      <button type="button" className="eg-button" disabled={busy} onClick={close}>关闭</button>
      {pending?<button type="button" className="eg-button primary" disabled={busy} onClick={()=>void lookup()}>查询原操作</button>
        :preview&&<button type="button" className="eg-button primary" disabled={locked||preview.sourceNodes.some(n=>!nodeMap[n])} onClick={()=>void submit()}>{auxiliary?'还原为新草稿':'导入草稿'}</button>}
    </>}>
      <div className="ps-backup-dialog">
        <p className="ps-backup-intro">{auxiliary?'备份包括站点、通道、点表、设备绑定、位置图、告警和控制配置，以及已保存的工程原件。':'导出不加密的 ZIP 备份，或将备份导入空白工程草稿。'}</p>
        {dirty&&<p className="ps-backup-notice" role="status">页面有未保存的修改，请先保存草稿。</p>}
        {pending&&<p className="ps-backup-notice" role="status">上次导入结果待核查，请查询原操作。</p>}
        <section className="ps-backup-section" aria-labelledby="ps-backup-export-title">
          <div><h3 id="ps-backup-export-title">导出配置</h3><p>选择需要保存的工程版本。</p></div>
          <div className="ps-backup-export-row"><label>导出版本<select value={selected} disabled={locked} onChange={event=>setSelected(event.target.value)}>
            {revisionId&&<option value={revisionId}>{revisionId===publishedRevisionId?'已发布配置':'已保存草稿'}</option>}{publishedRevisionId&&publishedRevisionId!==revisionId&&<option value={publishedRevisionId}>已发布配置</option>}</select></label>
            <button type="button" className="eg-button" disabled={locked||!selected} onClick={()=>void download()}>导出 ZIP</button></div>
        </section>
        {(auxiliary?!!targetRevision:revisionId&&!publishedRevisionId)&&<section className="ps-backup-section" aria-labelledby="ps-backup-import-title">
          <div><h3 id="ps-backup-import-title">{auxiliary?'还原工程':'导入配置'}</h3><p>{auxiliary?'确认后创建一个新草稿，发布后生效。':'仅支持导入尚未发布的空白工程草稿。'}</p></div>
          <div className="ps-backup-file-row"><label className={`ps-backup-file-button${locked?' is-disabled':''}`}>选择 ZIP 文件<input aria-label="选择 ZIP 文件" type="file" accept=".zip,application/zip" disabled={locked} onChange={event=>{const file=event.target.files?.[0];event.target.value='';void chooseFile(file);}}/></label><span title={fileName||undefined}>{fileName||`尚未选择文件，最大 ${archiveLimitMiB} MiB`}</span></div>
          {preview&&<div className="ps-backup-preview" aria-label="备份预检结果">
            <div className="ps-backup-preview-heading"><strong>备份信息</strong><span>确认后导入草稿</span></div>
            <dl className="ps-backup-details"><div><dt>来源工程</dt><dd>{preview.sourceProject}</dd></div><div><dt>备份时间</dt><dd>{backupTime(preview.backupTimeUtc)}（本地时间）</dd></div></dl>
            <div className="ps-backup-counts"><span>通道 <strong>{preview.channelCount}</strong></span><span>点位 <strong>{preview.pointCount}</strong></span>{auxiliary&&<><span>位置及画面 <strong>{preview.screenCount}</strong></span><span>告警规则 <strong>{preview.alarmCount}</strong></span><span>控制目标 <strong>{preview.controlCount}</strong></span></>}<span>转发目标 <strong>{preview.destinations.length}</strong></span></div>
            {preview.destinations.length>0&&<p className="ps-backup-destinations">转发目标：{preview.destinations.map(d=>d.name).join('、')}</p>}
            {preview.sourceNodes.length>0&&<div className="ps-backup-nodes"><strong>节点对应关系</strong><p>请核对来源节点对应的目标节点。</p>{preview.sourceNodes.map(node=><label key={node}><span>{preview.sourceNodeLabels?.[node]||`来源节点 ${node}`}</span><select value={nodeMap[node]||''} disabled={locked} onChange={event=>setNodeMap({...nodeMap,[node]:event.target.value})}><option value="">请选择目标节点</option>{preview.targetNodes.map(target=><option key={target} value={target}>{target}</option>)}</select></label>)}
              {preview.targetNodes.length===0&&<p className="ps-backup-warning">当前工程没有可用的目标节点，请先配置节点。</p>}</div>}
          </div>}
        </section>}
        {busy&&<p className="ps-backup-notice" role="status">正在处理，请稍候…</p>}
        {message&&<p className={failure?'ps-backup-notice is-error':'ps-backup-notice'} role={failure?'alert':'status'}>{message}</p>}
      </div>
    </Dialog>}
  </>;
}
