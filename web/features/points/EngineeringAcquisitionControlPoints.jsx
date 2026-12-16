import {usePointSequenceColumn} from '../../shared/ui/PointNameResizeHandle.jsx';
import React,{useEffect,useId,useMemo,useRef,useState} from 'react';
import {createForwardingClient} from '../forwarding/client.mjs';
import {createDataClient} from '../data/client.mjs';
import {displayPointUnit} from './published-readings.mjs';
import {createEquipmentClient} from '../equipment/client.mjs';
import {createScadaChannelClient} from '../channels/scada-client.mjs';
import {clearPendingForwardingOperation,persistPendingForwardingOperation,readPendingForwardingOperation} from '../forwarding/pending.mjs';
import {validId,uncertainError} from '../control/model.mjs';
import {Badge,Dialog,Icon} from '../../shared/ui/engineering-ui.jsx';
import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import {PointEditorContainer,PointMaintenanceToolbar} from './PointMaintenanceLayout.jsx';
import {CommandPointAddressField} from './CommandPointAddressField.jsx';
import {numberedOption,optionNumbers} from './numbered-options.mjs';
import {PointPasteDialog} from './PointPasteDialog.jsx';
import {checkPasteConflict,controlPasteFields,controlPastePrompt} from './acquisition-control-paste.mjs';
import {insertAfter} from './insert-after.mjs';
import './engineering-acquisition-control.css';

const noPoints=[];
const contains=(value,needle)=>String(value??'').toLowerCase().includes(needle);
async function readSelectedPoints(client,ids,version,signal,filters={}){
  const unique=[...new Set(ids)], result=[];
  for(let offset=0;offset<unique.length;offset+=100){
    signal.throwIfAborted();
    const page=await client.sourcePage({revisionRowVersion:version,pageSize:100,selectedPointIds:unique.slice(offset,offset+100),...filters},signal);
    result.push(...page.points);
  }
  return result;
}
function pointsForDevice(device,points,kind){
  const filtered=[...new Set(device.pointBindings.map(binding=>binding.pointId))].map(id=>points.get(id)).filter(Boolean);
  if(kind!=='setpoint')return filtered;
  const peers=new Map();
  for(const point of filtered)peers.set(point.unit,(peers.get(point.unit)||0)+1);
  return filtered.filter(point=>peers.get(point.unit)>1);
}
const title={open:'分闸',close:'合闸',setpoint:'遥调'};
const decimal=/^-?(?:0|[1-9]\d*)(?:\.\d+)?$/;
const empty=kind=>({action:kind==='setpoint'?'setpoint':'close',equipmentId:'',pointId:'',
  sourceGeneration:'1',ioa:'',minimum:'',maximum:'',step:'',
  feedbackPointId:'',feedbackGeneration:'1',tolerance:'0.1'});
function makeTarget(form,channel,anchor,feedback){
  const setpoint=form.action==='setpoint',ca=channel?.settings?.commonAddress,ioa=Number(form.ioa),channelId=channel?.id;
  const input=anchor?.inputs.find(i=>i.enabled&&i.channelId===channelId&&!i.protocol);
  const feedbackInput=feedback?.inputs.find(i=>i.enabled&&i.channelId===channelId&&!i.protocol);
  if(!input||!validId(input.bindingId)||!validId(form.equipmentId)||input.nodeId!==channel.nodeId)
    throw Error('请选择当前设备下已绑定到本通道的采集点。');
  if(!Number.isInteger(ca)||ca<1||ca>65535)throw Error('当前通道没有有效的 IEC 104 公共地址，请先检查采集通道配置。');
  if(!Number.isInteger(ioa)||ioa<1||ioa>0xffffff)throw Error('请从设备命令点表选择或填写有效的命令点号（1～16777215）。');
  if(setpoint&&(['minimum','maximum','step','tolerance'].some(k=>!decimal.test(form[k])||form[k].length>32)
    ||Number(form.minimum)>Number(form.maximum)||Number(form.step)<=0||Number(form.tolerance)<0
    ||!anchor.unit.trim()||!feedbackInput||feedback.id===anchor.id||feedbackInput.bindingId===input.bindingId
    ||feedback.unit!==anchor.unit||feedbackInput.nodeId!==input.nodeId))
    throw Error('请核对遥调上下限、正步长，并选择同单位的独立反馈点。');
  return {targetId:form.targetId||'target-'+crypto.randomUUID(),equipmentId:form.equipmentId,nodeId:input.nodeId,pointId:anchor.id,
    targetBindingId:input.bindingId,sourceGeneration:form.sourceGeneration,action:form.action,
    parameterType:setpoint?'decimal':'none',minimum:setpoint?form.minimum:'',maximum:setpoint?form.maximum:'',
    approvalRequired:true,configRevision:'forwarding-config-only',enabled:false,executionMode:'protocol',
    operation:{name:title[form.action],unit:setpoint?anchor.unit:'',step:setpoint?form.step:'',choices:[],maximumAgeMillis:0},
    protocolControl:{schemaVersion:2,kind:'iec104Typed',channelId,commonAddress:ca,ioa,selectBeforeExecute:true,
      typeId:setpoint?50:45,valueSource:setpoint?'parameter':'fixed',value:setpoint?'':(form.action==='close'?'1':'0'),scale:'1',offset:'0'},
    ...(setpoint?{feedback:{pointId:feedback.id,bindingId:feedbackInput.bindingId,sourceGeneration:form.feedbackGeneration,
      timeoutMillis:5000,predicate:{kind:'range',value:'',minimum:form.tolerance,maximum:form.tolerance},expectedSource:'parameter'}}:{})};
}

async function loadControlChannel(context,channelId,version,signal){
  const channels=createScadaChannelClient(context);
  let cursor='';
  for(let i=0;i<6;i++){
    const page=await channels.list(context.revisionId,cursor,signal);
    if(page.revisionRowVersion!==version)throw Error('工程草稿已变化，请重新读取。');
    const channel=page.channels.find(item=>item.id===channelId);
    if(channel){
      const ca=channel.settings?.commonAddress;
      if(channel.enabled&&channel.protocol==='iec104'&&channel.roleLabel!=='转发'&&Number.isInteger(ca)&&ca>0&&ca<=65535)return channel;
      break;
    }
    if(!page.nextAfterChannelId)break;
    cursor=page.nextAfterChannelId;
  }
  throw Error('请选择已配置公共地址且启用的 IEC 104 采集通道。');
}

export function EngineeringAcquisitionControlPoints({context,channelId,kind,onPendingChange,typePanel,tabs}){
  const client=useMemo(()=>createForwardingClient(context),[context.projectId,context.revisionId,context.csrfToken]);
  const [page,setPage]=useState(null),[reading,setReading]=useState(true),[reload,refresh]=useState(0);
  const [form,setForm]=useState(null),[remove,setRemove]=useState(null),[busy,setBusy]=useState(false),[error,setError]=useState('');
  const [search,setSearch]=useState(''),[appliedSearch,setAppliedSearch]=useState('');
  const [pageIndex,setPageIndex]=useState(1),[pageSize,setPageSize]=useState(50);
  const [paste,setPaste]=useState(null);
  const [pending,setPending]=useState(()=>readPendingForwardingOperation(context));
  const blocker=useRef(onPendingChange),callbacks=useRef(context);blocker.current=onPendingChange;callbacks.current=context;
  const abortRef=useRef(null),formId=useId();
  const [directory,setDirectory]=useState(null),[catalog,setCatalog]=useState(null),[retry,setRetry]=useState(0);
  const [nameCatalog,setNameCatalog]=useState(null),[deviceSearch,setDeviceSearch]=useState('');
  const revisionVersion=page?.revisionRowVersion,formOpen=!!form,deviceId=form?.equipmentId||'';
  const points=page?.configuration.controlPoints||noPoints,mappings=page?.configuration.controlMappings||noPoints;
  const channelTargets=useMemo(()=>points.filter(t=>t.protocolControl.channelId===channelId&&
    (t.action==='setpoint')===(kind==='setpoint')),[points,channelId,kind]);
  const needsCandidates=formOpen||!!paste;
  const needsDirectory=needsCandidates||channelTargets.length>0;
  const metadata=directory?.version===revisionVersion?directory:null;
  const candidates=catalog?.version===revisionVersion?catalog:null;
  const equipment=candidates?.devices.find(device=>device.equipmentId===deviceId);
  const deviceFilter=deviceSearch.trim().toLowerCase();
  const deviceNumbers=optionNumbers(candidates?.devices||[],d=>d.equipmentId);
  const deviceOptions=(candidates?.devices||[]).filter(d=>d.equipmentId===deviceId||contains(d.name,deviceFilter)||String(deviceNumbers.get(d.equipmentId))===deviceFilter);
  const devicePoints=equipment?.points||noPoints,pointNumbers=optionNumbers(devicePoints);
  const anchor=devicePoints.find(p=>p.id===form?.pointId);
  const feedbackOptions=devicePoints.filter(p=>anchor&&p.id!==anchor.id&&p.unit===anchor.unit);
  const feedback=feedbackOptions.find(p=>p.id===form?.feedbackPointId);
  const readyToSave=!!candidates?.channel&&!!anchor&&(kind!=='setpoint'||!!feedback);
  const equipmentById=useMemo(()=>new Map((metadata?.equipment||[]).map(d=>[d.equipmentId,d])),[metadata]);
  const pointNames=nameCatalog?.targets===channelTargets?nameCatalog.names:null;
  const pointLabel=(t,id=t.pointId)=>pointNames?.get(id)||equipmentById.get(t.equipmentId)?.pointBindings.find(binding=>binding.pointId===id)?.reportedName||'点位名称不可用';

  useEffect(()=>{
    if(!revisionVersion||!needsDirectory)return;
    const abort=new AbortController(),signal=abort.signal;
    const equipmentClient=createEquipmentClient(context);
    void (context.published?equipmentClient.published(signal):equipmentClient.draft(signal)).then(body=>{
      if(body.revisionId!==context.revisionId||body.revisionRowVersion!==revisionVersion)throw Error('工程版本已变化，请重新读取。');
      if(!signal.aborted)setDirectory({version:revisionVersion,equipment:body.directory.equipment});
    }).catch(reason=>{
      if(signal.aborted)return;
      if(reason.status===401)callbacks.current.onSessionExpired?.();
      setDirectory({version:revisionVersion,error:reason.message,equipment:[]});
    });
    return()=>abort.abort();
  },[client,context.published,revisionVersion,needsDirectory,retry]);

  useEffect(()=>{
    if(!channelTargets.length||!revisionVersion)return;
    const abort=new AbortController(),signal=abort.signal;
    const ids=[...new Set(channelTargets.flatMap(t=>[t.pointId,t.feedback?.pointId]).filter(Boolean))];
    async function loadNames(){
      const names=new Map();
      if(context.published){
        const data=createDataClient({projectId:context.projectId,purpose:'realtime'});
        let index=0;
        await Promise.all(Array.from({length:Math.min(4,ids.length)},async()=>{
          while(index<ids.length&&!signal.aborted){
            const id=ids[index++];
            const result=await data.points({projectId:context.projectId,expectedActiveRevisionId:context.revisionId,exactPointId:id,limit:1},signal);
            const point=result.points[0];
            if(point?.metadataRevisionId===context.revisionId&&!point.metadataUnavailable)names.set(id,point.name);
          }
        }));
      }else{
        for(const point of await readSelectedPoints(client,ids,revisionVersion,signal,{acquiredOnly:false}))names.set(point.id,point.name);
      }
      if(!signal.aborted)setNameCatalog({targets:channelTargets,names});
    }
    void loadNames().catch(reason=>{
      if(signal.aborted)return;
      abort.abort();
      if(reason.status===401)callbacks.current.onSessionExpired?.();
      setNameCatalog({targets:channelTargets,names:new Map(),error:'点位名称读取失败，仍可按命令点号或 ID 搜索。'});
    });
    return()=>abort.abort();
  },[client,context.published,revisionVersion,channelTargets,retry]);

  useEffect(()=>{
    if(!needsCandidates||!metadata||metadata.error)return;
    const abort=new AbortController(),signal=abort.signal;
    async function loadCandidates(){
      const channel=await loadControlChannel(context,channelId,revisionVersion,signal);
      const sourcePoints=await readSelectedPoints(client,metadata.equipment.flatMap(device=>device.pointBindings.map(b=>b.pointId)),
        revisionVersion,signal,{channelId,pointType:kind==='setpoint'?'analog':'single_point'});
      const eligible=new Map(sourcePoints.filter(p=>p.sourceStatus==='active'&&(kind!=='setpoint'||p.unit.trim())&&
        p.inputs.some(i=>i.enabled&&i.channelId===channelId&&!i.protocol&&i.nodeId===channel.nodeId)).map(p=>[p.id,p]));
      const devices=metadata.equipment.map(device=>({...device,points:pointsForDevice(device,eligible,kind)}))
        .filter(device=>device.points.length).sort((a,b)=>a.name.localeCompare(b.name,'zh-CN'));
      if(!signal.aborted)setCatalog({version:revisionVersion,channel,devices});
    }
    setCatalog(null);
    void loadCandidates().catch(reason=>{
      if(signal.aborted)return;
      if(reason.status===401)callbacks.current.onSessionExpired?.();
      setCatalog({version:revisionVersion,devices:[],error:reason.message});
    });
    return()=>abort.abort();
  },[needsCandidates,metadata,revisionVersion,client,channelId,kind]);

  const editable=context.editable&&!context.published&&!busy&&!reading&&!pending&&!!page&&!!context.actorUserId;
  const mapped=new Set(mappings.map(r=>r.targetId));
  const reference=form?.afterTargetId&&points.find(t=>t.targetId===form.afterTargetId&&
    t.protocolControl.channelId===channelId&&(t.action==='setpoint')===(kind==='setpoint'));
  const label=kind==='setpoint'?'遥调点':'遥控点';
  const locked=busy||!!form||!!remove||!!paste;
  const rows=channelTargets.filter(t=>!appliedSearch||[
    equipmentById.get(t.equipmentId)?.name,pointLabel(t),t.feedback&&pointLabel(t,t.feedback.pointId),
    t.pointId,t.targetId,t.equipmentId,t.feedback?.pointId,title[t.action],t.protocolControl.ioa
  ].some(value=>contains(value,appliedSearch)));
  const totalPages=Math.max(1,Math.ceil(rows.length/pageSize));
  const currentPage=Math.min(pageIndex,totalPages);
  const pageOffset=(currentPage-1)*pageSize;
  function closeForm(){if(!busy){setForm(null);if(!pending)setError('');}}

  useEffect(()=>{blocker.current?.(locked);},[locked]);
  useEffect(()=>()=>{abortRef.current?.abort();blocker.current?.(false);},[]);
  useEffect(()=>{
    const abort=new AbortController();
    setReading(true);setPage(null);
    const read=context.published?client.published:client.draft;
    void read(abort.signal).then(result=>{
      if(abort.signal.aborted)return;
      if(result.revisionId!==context.revisionId)throw Error('工程版本已变化，请刷新采集配置。');
      setPage(result);
    }).catch(reason=>{if(!abort.signal.aborted)failure(reason);}).finally(()=>{if(!abort.signal.aborted)setReading(false);});
    return()=>abort.abort();
  },[client,context.published,context.refreshVersion,reload]);
  function failure(reason){if(reason.status===401)callbacks.current.onSessionExpired?.();setError(reason.message);}
  function beginInsert(t,row){
    setError('');
    setDeviceSearch('');setForm({...empty(kind),afterTargetId:t.targetId,afterRow:row});
  }
  function edit(t){
    const p=t.protocolControl,f=t.feedback;
    setError('');
    setDeviceSearch('');setForm({...empty(kind),targetId:t.targetId,action:t.action,equipmentId:t.equipmentId,
      pointId:t.pointId,sourceGeneration:t.sourceGeneration,ioa:String(p.ioa),
      minimum:t.minimum,maximum:t.maximum,step:t.operation?.step||'',
      feedbackPointId:f?.pointId||'',feedbackGeneration:f?.sourceGeneration||'1',tolerance:f?.predicate.minimum||'0.1'});
  }
  async function mutate(){
    if(!editable||!form&&!remove||mapped.has(form?.targetId||remove?.targetId))return;
    let next;
    try {
      if(remove)next=points.filter(t=>t.targetId!==remove.targetId);
      else {
        if(form.afterTargetId&&!reference)throw Error('参考点已变化，请重新选择后再插入。');
        const target=makeTarget(form,candidates?.channel,anchor,feedback);
        if(form.targetId)next=points.map(t=>t.targetId===form.targetId?target:t);
        else {
          if(points.length>=256)throw Error('当前工程最多配置 256 个遥控遥调点。');
          next=insertAfter(points,target,reference?t=>t.targetId===reference.targetId:undefined);
        }
      }
    } catch(e){setError(e.message);return;}
    await saveTargets(next);
  }
  function reviewPaste(text){
    if(!editable||!candidates?.channel)throw Error(candidates?.error||metadata?.error||'正在读取当前通道的点位，请稍后重试。');
    const fields=controlPasteFields(text,kind==='setpoint');
    if(points.length+fields.length>256)throw Error('当前工程最多配置 256 个遥控遥调点。');
    const catalog=candidates.devices.flatMap(device=>device.points.map(point=>({point,device})));
    const occupied=points.filter(t=>t.protocolControl.channelId===channelId);
    return fields.map(row=>{
      const matches=catalog.filter(({point})=>point.name===row.name);
      if(matches.length!==1)throw Error(`第 ${row.line} 行：当前通道没有唯一匹配的已绑定点“${row.name}”。`);
      const {device,point}=matches[0];
      if(point.inputs.filter(i=>i.enabled&&i.channelId===channelId&&!i.protocol&&i.nodeId===candidates.channel.nodeId).length!==1)
        throw Error(`第 ${row.line} 行：关联点有多个可用输入，无法唯一定位。`);
      const feedback=device.points.filter(p=>p.name===row.feedbackName);
      if(row.feedbackName&&(feedback.length!==1||feedback[0].inputs.filter(i=>i.enabled&&i.channelId===channelId&&!i.protocol&&i.nodeId===candidates.channel.nodeId).length!==1))
        throw Error(`第 ${row.line} 行：同一设备内没有唯一可用的反馈点“${row.feedbackName}”。`);
      let target;
      try{target=makeTarget({...empty(kind),...row,equipmentId:device.equipmentId},candidates.channel,point,feedback[0]);}
      catch(reason){throw Error(`第 ${row.line} 行：${reason.message}`);}
      checkPasteConflict(occupied,target,t=>t.protocolControl.ioa,row.line);
      occupied.push(target);
      return {name:row.name,detail:`${device.name} / ${title[row.action]} / ${row.ioa}${row.feedbackName?` / 反馈：${row.feedbackName} / ${row.minimum}～${row.maximum}（步长 ${row.step}，允许偏差 ${row.tolerance}）`:''}`,target,baseline:page};
    });
  }
  async function applyPaste(rows){
    if(!editable||!paste||rows.some(row=>row.baseline!==page))throw Error('工程草稿已变化，请重新预览。');
    let after=paste.afterTargetId;
    if(after&&!channelTargets.some(t=>t.targetId===after))throw Error('插入参考点已变化，请重新选择。');
    let next=points;
    for(const {target} of rows){
      next=insertAfter(next,target,after?t=>t.targetId===after:undefined);
      after=target.targetId;
    }
    await saveTargets(next,true);
  }
  async function saveTargets(next,reportPasteError=false){
    const op=crypto.randomUUID();
    if(!persistPendingForwardingOperation(context,op)){setError('无法保留操作 ID，请核查原操作。');setPending(readPendingForwardingOperation(context));if(reportPasteError)throw Error('无法保留操作 ID，请核查原操作。');return;}
    const abort=new AbortController();abortRef.current=abort;setBusy(true);setError('');
    const configuration={...page.configuration};
    if(next.length)configuration.controlPoints=next;else delete configuration.controlPoints;
    try{
      await client.save(configuration,page.configurationRowVersion,page.revisionRowVersion,op,abort.signal);
      clearPendingForwardingOperation(context,op);
      if(!abort.signal.aborted){
        setForm(null);setRemove(null);refresh(v=>v+1);context.onChanged?.(context.revisionId);
      }
    }catch(e){
      if(!uncertainError(e))clearPendingForwardingOperation(context,op);
      if(!abort.signal.aborted){
        failure(e);
        if(uncertainError(e)){setPending({operationId:op});setError('保存结果未知，核验原操作前不会重发。');}
        else if(e.status===409)refresh(v=>v+1);
        if(reportPasteError)throw Error(uncertainError(e)?'保存结果未知。请关闭窗口并核验原操作，不会自动重发。':e.message);
      }
    }finally{if(!abort.signal.aborted)setBusy(false);}
  }
  async function verify(){
    if(!pending||busy||context.published)return;
    const abort=new AbortController();abortRef.current=abort;setBusy(true);
    try{await client.operation(pending.operationId,abort.signal);
      clearPendingForwardingOperation(context,pending.operationId);
      if(!abort.signal.aborted){setPending(null);setForm(null);setRemove(null);setError('已确认原保存结果。');refresh(v=>v+1);context.onChanged?.(context.revisionId);}
    }catch(e){if(!abort.signal.aborted)failure(e);}
    finally{if(!abort.signal.aborted)setBusy(false);}
  }
  const sequenceColumn=usePointSequenceColumn();
  const field=(key,label,attrs={})=><label key={key}>{label}<input {...attrs} value={form[key]} disabled={!editable}
    onChange={e=>setForm({...form,[key]:e.target.value})}/></label>;
  const verifyButton=pending&&<button className="eg-button" type="button" disabled={busy||context.published} onClick={verify}>核验原保存操作</button>;
  return <div className="eg-device-points eg-config-data">
    <section className="eg-list-pane ps-point-list" aria-label="采集点列表">
      <div className="eg-pane-heading">{tabs}
        <PointMaintenanceToolbar search={search} onSearchChange={setSearch} locked={locked}
          searchLabel="按设备名、点名或命令点号搜索" placeholder="搜索设备名、点名或命令点号" onSearch={()=>{setAppliedSearch(search.trim().toLowerCase());setPageIndex(1);}}>
          {!context.published&&<button className="eg-button primary" type="button" disabled={!editable||locked||!channelId} onClick={()=>{setDeviceSearch('');setForm(empty(kind));setError('');}}>
              <Icon name="plus"/>添加{label}</button>}
          {!context.published&&<button className="eg-button" type="button" disabled={!editable||locked||!channelId||points.length>=256}
            onClick={()=>setPaste({})}>粘贴新增</button>}
        </PointMaintenanceToolbar>
      </div>
      {rows.length?<div {...typePanel} className="eg-table-wrap ps-point-table-wrap">
        <table className="eg-data-table ps-point-table">
          <colgroup>{sequenceColumn.col}<col/><col className="ps-col-type"/><col className="ps-col-address"/><col/><col className="ps-col-value"/>{!context.published&&<col className="ps-col-actions"/>}</colgroup>
          <thead><tr>{sequenceColumn.heading}{['设备 / 点位','动作','命令地址','反馈','状态',...(!context.published?['操作']:[])].map(heading=><th key={heading} scope="col">{heading}</th>)}</tr></thead>
          <tbody>{rows.slice(pageOffset,pageOffset+pageSize).map((t,index)=>{
            const linked=mapped.has(t.targetId),address=`${t.protocolControl.commonAddress} / ${t.protocolControl.ioa}`;
            return <tr key={t.targetId} className={(form?.targetId||form?.afterTargetId)===t.targetId?'selected':undefined}>
              <td className="ps-point-row-index">{pageOffset+index+1}</td>
              <td title={`设备 ID：${t.equipmentId} · 点位 ID：${t.pointId}`}>
                {context.published||linked?<span className="ps-point-text">{pointLabel(t)}</span>:
                  <button className="ps-point-name" type="button" disabled={!editable||locked} onClick={()=>edit(t)}>{pointLabel(t)}</button>}
                <small>{equipmentById.get(t.equipmentId)?.name||'设备名称不可用'}</small>
              </td>
              <td>{title[t.action]}</td><td className="ps-point-address" title={`公共地址 / IOA：${address}`}>{address}</td>
              <td title={t.feedback?.pointId}>{t.feedback?pointLabel(t,t.feedback.pointId):'—'}</td>
              <td><Badge tone={t.enabled?'blue':'neutral'}>{t.enabled?'配置启用':'停用'}</Badge></td>
              {!context.published&&<td><div className="ps-point-row-actions">
                {linked?<span title="已关联转发映射，请先解除映射">已关联转发</span>:
                  <button className="ps-point-action" type="button" disabled={!editable||locked} onClick={()=>edit(t)}>编辑</button>}
                <button className="ps-point-action" type="button" disabled={!editable||locked||points.length>=256}
                  aria-label={`参考 ${pointLabel(t)} 插入${label}`} title="在此行后插入" onClick={()=>beginInsert(t,pageOffset+index+1)}>插入</button>
                <button className="ps-point-action" type="button" disabled={!editable||locked||points.length>=256}
                  aria-label={`参考 ${pointLabel(t)} 粘贴插入${label}`} onClick={()=>setPaste({afterTargetId:t.targetId})}>粘贴插入</button>
                {!linked&&<button className="ps-point-action" type="button" disabled={!editable||locked} onClick={()=>setRemove(t)}>删除</button>}
              </div></td>}
            </tr>;
          })}</tbody>
        </table>
      </div>:<div {...typePanel} className="eg-empty">
        <strong>{reading?'正在读取点表':!page?'点表尚未读取':appliedSearch?'未找到匹配点':`暂无${label}`}</strong>
        {!reading&&!page?<button className="eg-button" type="button" onClick={()=>refresh(v=>v+1)}>重新读取</button>:
          page&&<p>{appliedSearch?'调整搜索条件后重试。':context.published?'当前通道没有已发布的点位。':'可以添加点。'}</p>}
      </div>}
      {paste&&<PointPasteDialog title={paste.afterTargetId?'粘贴插入'+label:'粘贴新增'+label}
        prompt={controlPastePrompt(kind==='setpoint')} busy={busy} onClose={()=>setPaste(null)} review={reviewPaste} onApply={applyPaste}/>}
      <TablePagination pageNumber={currentPage} pageSize={pageSize} loading={reading} totalCount={page?rows.length:null}
        totalPages={totalPages} disabled={!page||reading||locked} onPage={index=>setPageIndex(index==='last'?totalPages:index)}
        onPageSize={size=>{setPageSize(size);setPageIndex(1);}}/>
      {!form&&!remove&&(error||pending||metadata?.error||nameCatalog?.error)&&<div className="eg-pane-footnote">
        {error&&<p className="eg-inline-alert" role="status">{error}</p>}
        {(metadata?.error||nameCatalog?.error)&&<><p role="status">部分名称未能读取。</p>
          <button className="eg-button" type="button" onClick={()=>setRetry(r=>r+1)}>重新读取名称</button></>}
        {verifyButton}
      </div>}
    </section>
    {remove&&<Dialog title={`删除点 · ${pointLabel(remove)}`} busy={busy} onClose={()=>{if(!busy)setRemove(null);}}>
      <p>删除只修改配置草稿，不会下发。已有转发引用需要先解除。</p>
      {error&&<p className="eg-inline-alert" role="alert">{error}</p>}
      <div className="eg-toolbar">{verifyButton}<button className="eg-button primary" type="button" disabled={!editable} onClick={mutate}>确认删除</button>
        <button className="eg-button" type="button" disabled={busy} onClick={()=>setRemove(null)}>取消</button></div>
    </Dialog>}
    {form&&<PointEditorContainer drawer title={form.targetId?`编辑点 · ${pointLabel(form)}`:`${form.afterTargetId?'插入':'添加'}${label}`} busy={busy} onClose={closeForm}
      footer={<>{verifyButton}
        <button className="eg-button" type="button" disabled={busy} onClick={closeForm}>取消</button>
        <button className="eg-button primary" type="submit" form={formId} disabled={!editable||!readyToSave||!form.ioa||!!form.afterTargetId&&!reference} title="仅保存配置草稿，不会下发命令">保存</button>
      </>}>
      <form id={formId} className="ps-compact-point-editor ps-control-compact" onSubmit={e=>{e.preventDefault();void mutate();}}>
        {form.afterTargetId&&<p className="ps-point-insert-context">{reference?`插在「${pointLabel(reference)}」后，成为列表第 ${form.afterRow+1} 行。后续行顺延，已有命令点号不变。`:'参考点已变化，请关闭后重新选择。'}</p>}
        <label>筛选设备<input type="search" value={deviceSearch} disabled={!editable||!candidates?.devices.length}
          onChange={e=>setDeviceSearch(e.target.value)} placeholder="输入设备名称或序号"/></label>
        <label>设备<select value={deviceId} disabled={!editable||!deviceOptions.length}
          onChange={e=>setForm({...form,equipmentId:e.target.value,pointId:'',feedbackPointId:'',ioa:''})}>
          <option value="">{metadata?.error||candidates?.error?'设备不可用':!candidates?'正在筛选本通道设备…':
            !candidates.devices.length?'本通道没有适用设备':!deviceOptions.length?'没有匹配的设备':'请选择设备'}</option>
          {deviceId&&!equipment&&<option value={deviceId}>当前设备不可用，请重新选择</option>}
          {deviceOptions.map(device=><option key={device.equipmentId} value={device.equipmentId}>{numberedOption(deviceNumbers.get(device.equipmentId),device.name,'设备名称不可用')}</option>)}
        </select></label>
        <label>{kind==='setpoint'?'关联遥测':'关联遥信'}<select value={form.pointId} disabled={!editable||!devicePoints.length}
          onChange={e=>setForm({...form,pointId:e.target.value,feedbackPointId:'',ioa:''})}>
          <option value="">{devicePoints.length?'请选择采集点':'请先选择设备'}</option>
          {form.pointId&&!anchor&&<option value={form.pointId}>当前点位不可用，请重新选择</option>}
          {devicePoints.map(point=><option key={point.id} value={point.id}>{numberedOption(pointNumbers.get(point.id),point.name)}</option>)}
        </select></label>
        {kind==='control'&&<label>动作<select value={form.action} disabled={!editable} onChange={e=>setForm({...form,action:e.target.value,ioa:''})}>
          <option value="open">分闸</option><option value="close">合闸</option>
        </select></label>}
        <CommandPointAddressField key={JSON.stringify([deviceId,form.pointId,form.action])} value={form.ioa} disabled={!editable||!anchor}
          onChange={ioa=>setForm(current=>({...current,ioa}))}/>
        {kind==='setpoint'&&anchor&&<>
          <label>反馈遥测<select value={form.feedbackPointId} disabled={!editable||!feedbackOptions.length}
            onChange={e=>setForm({...form,feedbackPointId:e.target.value})}>
            <option value="">{!anchor?'请先选择关联遥测':feedbackOptions.length?'请选择反馈点':'没有同单位的独立反馈点'}</option>
            {form.feedbackPointId&&!feedback&&<option value={form.feedbackPointId}>当前反馈点不可用，请重新选择</option>}
            {feedbackOptions.map(point=><option key={point.id} value={point.id}>{numberedOption(pointNumbers.get(point.id),point.name)}</option>)}
          </select></label>
          <div className="ps-control-field-pair">
            {field('minimum',anchor?.unit?`下限（${displayPointUnit(anchor.unit)}）`:'下限',{required:true,inputMode:'decimal'})}
            {field('maximum',anchor?.unit?`上限（${displayPointUnit(anchor.unit)}）`:'上限',{required:true,inputMode:'decimal'})}
          </div>
          {field('step',`最小调节步长（${displayPointUnit(anchor.unit)}）`,{required:true,inputMode:'decimal',placeholder:'按装置允许的步长填写'})}
        </>}
        {(metadata?.error||candidates?.error)&&<div><p className="eg-inline-alert" role="alert">{metadata?.error||candidates?.error}</p>
          <button className="eg-button" type="button" disabled={!editable} onClick={()=>setRetry(r=>r+1)}>重新读取</button></div>}
        {error&&<p className="eg-inline-alert" role="alert">{error}</p>}
      </form>
    </PointEditorContainer>}
  </div>;
}
