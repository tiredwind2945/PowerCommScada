import {ProjectTemplateEditor} from '../../features/equipment/ProjectTemplateEditor.jsx';
import {executeProjectTemplateBatch} from '../../features/equipment/project-template-batch.mjs';
import {EquipmentScopeEditor} from '../../features/equipment/EquipmentScopeEditor.jsx';
import {readTemplatePolicyPending} from '../../features/equipment/template-policy-pending.mjs';
import {TemplatePolicyEditor} from '../../features/equipment/TemplatePolicyEditor.jsx';
import {CardTemplateEditor} from '../../features/equipment/CardTemplateEditor.jsx';
import {monitoringProfile} from '../../features/auxiliary/monitoring.mjs';
import {MonitoringImport} from '../../features/auxiliary/MonitoringImport.jsx';
import {MonitoringEditor} from '../../features/auxiliary/MonitoringEditor.jsx';
import {monitoringDirectoryChecks} from '../../features/auxiliary/monitoring-checks.mjs';
import {MonitoringDirectoryChecks,MonitoringRoleChecks} from '../../features/auxiliary/MonitoringChecks.jsx';
import {readEquipmentCheckCatalog} from '../../features/equipment/catalog-check.mjs';
import {equipmentReviewPointIds,readEquipmentPointReviewBatch} from '../../features/equipment/point-review-batch.mjs';
import {createScadaChannelClient} from '../../features/channels/scada-client.mjs';
import React,{useEffect,useMemo,useRef,useState} from 'react';
import {auxiliaryModules,moduleFor} from '../../features/auxiliary/model.mjs';
import {cardDefinitions,cardDefinitionForCategory,configureCardType} from '../../features/auxiliary/device-cards/definitions.mjs';
import {createEquipmentClient} from '../../features/equipment/client.mjs';
import {spatialCategoryError} from '../../features/equipment/auxiliary-spatial.mjs';
import {areaTypes,attributeTypes,pointTypes,validateDirectory,createStation,createArea,createEquipment,newStableId,equipmentLocation,compatiblePoints,setAttributeValue,bindPoint} from '../../features/equipment/model.mjs';
import {readPendingEquipmentOperation,persistPendingEquipmentOperation,clearPendingEquipmentOperation} from '../../features/equipment/pending.mjs';
import {AuxiliaryConfiguration} from '../../features/auxiliary/AuxiliaryConfiguration.jsx';
import {cardBindingReport,cardTypeChange} from '../../features/auxiliary/device-cards/configuration.mjs';
import {EquipmentUnknownSave} from '../../features/equipment/EquipmentUI.jsx';
import '../../features/equipment/equipment.css';
import '../../features/common/central-engineering-list.css';
const ids={stations:'stationId',areas:'areaId',equipment:'equipmentId'};
export function EquipmentWorkspace({context,renderWorkspace}){
  const [page,setPage]=useState(null),[directory,setDirectory]=useState(null),[baseline,setBaseline]=useState(''),[selection,setSelection]=useState(null),[points,setPoints]=useState([]),[pointCursor,setPointCursor]=useState(''),[pointVersion,setPointVersion]=useState('');
  const [pointReview,setPointReview]=useState(null);
  const [reviewingMatchingPoints,setReviewingMatchingPoints]=useState(false);
  const [busy,setBusy]=useState(false),[conflict,setConflict]=useState(false),[unknown,setUnknown]=useState(()=>readPendingEquipmentOperation(context)),[message,setMessage]=useState(context.business==='central'||context.business==='auxiliary'&&context.revisionId?'':'选择工程草稿后建立站点与设备。'),[typeChange,setTypeChange]=useState(null);
  const [scopeDirty,setScopeDirty]=useState(false);
  const [equipmentSearch,setEquipmentSearch]=useState(''),[managementOpen,setManagementOpen]=useState(false),[loadError,setLoadError]=useState('');
  const central=context.business==='central';
  const [templateApplications,setTemplateApplications]=useState([]);
  const [templateBatchReport,setTemplateBatchReport]=useState(null);
  const [checkEvidence,setCheckEvidence]=useState(null),[policyDirty,setPolicyDirty]=useState(false),[policyReference,setPolicyReference]=useState(()=>readTemplatePolicyPending(context));
  const detailRef=useRef(null),checkingRef=useRef(null),matchingRequest=useRef(null);
  const catalogScope=JSON.stringify([context.projectId,context.revisionId,context.actorUserId,context.epoch,context.refreshVersion]);
  const callbacks=useRef(context),serial=useRef(0),controller=useRef(null);callbacks.current=context;
  const client=useMemo(()=>createEquipmentClient(context),[context.projectId,context.revisionId,context.csrfToken]);
  const hasMatchingReview=!!renderWorkspace;
  const matchingPointIds=useMemo(()=>hasMatchingReview?equipmentReviewPointIds(directory):null,[hasMatchingReview,directory]);
  const matchingKey=matchingPointIds&&JSON.stringify([catalogScope,[...matchingPointIds].sort()]);
  const matchingPointReview=context.visible&&pointReview&&pointReview.key===matchingKey
    &&pointReview.page===page&&pointReview.client===client?pointReview:null;
  const usableEvidence=checkEvidence?.scopeKey===catalogScope&&checkEvidence.client===client?checkEvidence:null;
  const channelsClient=useMemo(()=>createScadaChannelClient(context),[context.projectId,context.revisionId,context.csrfToken]);
  useEffect(()=>{cancelMatchingReview();setCheckEvidence(null);setPointReview(null);setPoints([]);setPointVersion('');setPointCursor('');if(checkingRef.current){serial.current++;checkingRef.current.abort();checkingRef.current=null;setBusy(false);setPoints([]);setPointVersion('');setPointCursor('');}},[client,context.visible,context.refreshVersion,context.epoch,context.actorUserId]);
  const dirty=!!directory && JSON.stringify(directory)!==baseline;
  useEffect(()=>{callbacks.current.onPendingChange?.(dirty || !!unknown || policyDirty || !!policyReference || scopeDirty);},[dirty,unknown,policyDirty,policyReference,scopeDirty]);
  useEffect(()=>()=>{serial.current++;controller.current?.abort();matchingRequest.current?.controller.abort();matchingRequest.current=null;callbacks.current.onPendingChange?.(false);},[]);
  useEffect(()=>{if(!context.visible){serial.current++;controller.current?.abort();setBusy(false);setCheckEvidence(null);setPoints([]);setPointVersion('');setPointCursor('');return;}if(context.projectId && context.revisionId && !dirty && !unknown && !policyDirty)void load();},[client,context.visible,context.refreshVersion]);
  useEffect(()=>{if(!context.readOnly||!context.visible)return;const timer=setInterval(()=>{if(!controller.current?.signal.aborted)void load();},15000);return()=>clearInterval(timer);},[client,context.readOnly,context.visible]);
  useEffect(()=>{if(!dirty && !unknown)return;const warn=event=>{event.preventDefault();event.returnValue='';};window.addEventListener('beforeunload',warn);return()=>window.removeEventListener('beforeunload',warn);},[dirty,unknown]);
  useEffect(()=>{if(central && context.openReference?.equipmentId)setManagementOpen(true);},[central,context.openReference?.equipmentId]);
  useEffect(()=>{if(central && (policyReference||policyDirty||scopeDirty))setManagementOpen(true);},[central,policyReference,policyDirty,scopeDirty]);
  const baseEditable=!context.readOnly && context.editable && !busy && !conflict && !unknown;
  const editable=baseEditable && !policyDirty && !policyReference && !scopeDirty;
  const selected=selection && directory?.[selection.list].find(item=>item[ids[selection.list]]===selection.id);
  const policyDevice=policyReference?(directory?.equipment.find(d=>d.equipmentId===policyReference.equipmentId)||{equipmentId:policyReference.equipmentId}):selection?.list==='equipment'?selected:null;
  useEffect(()=>{setPolicyReference(readTemplatePolicyPending(context));},[catalogScope]);
  function cancelMatchingReview(){
    if(!matchingRequest.current)return false;
    matchingRequest.current.controller.abort();
    matchingRequest.current=null;
    setReviewingMatchingPoints(false);
    return true;
  }
  function begin(){cancelMatchingReview();controller.current?.abort();controller.current=new AbortController();setBusy(true);return ++serial.current;}
  function failure(error){setCheckEvidence(null);setPoints([]);setPointVersion('');setPointCursor('');if([401,403,409].includes(error.status))setPointReview(null);if(error.status===401)callbacks.current.onSessionExpired?.();if(error.status===403){setDirectory(null);setPage(null);setSelection(null);setPoints([]);}if(error.status===409)setConflict(true);setMessage(error.message || '读取失败，请重试。');}
  function install(body){setTemplateApplications([]);setCheckEvidence(null);setPointReview(null);setPage(body);setDirectory(body.directory);setBaseline(JSON.stringify(body.directory));setConflict(false);setTypeChange(null);setSelection(current=>context.openReference?.equipmentId?(body.directory.equipment.some(item=>item.equipmentId===context.openReference.equipmentId)?{list:'equipment',id:context.openReference.equipmentId}:null):current && body.directory[current.list].some(item=>item[ids[current.list]]===current.id)?current:null);setPoints([]);setPointCursor('');setPointVersion('');}
  async function load(){const n=begin();setLoadError('');try{const body=await (context.readOnly?client.published(controller.current.signal):client.draft(controller.current.signal));if(n!==serial.current)return;if(context.readOnly&&body.revisionId!==context.revisionId){setDirectory(null);throw Object.assign(Error('已发布版本已变化，请刷新工程后查看。'),{status:409});}install(body);setMessage(context.openReference?.equipmentId&&!body.directory.equipment.some(item=>item.equipmentId===context.openReference.equipmentId)?'目标设备不在当前草稿中，请核对工程和草稿版本。':(central?'':'保存只修改草稿；运行目录在工程检查与发布后更新。'));}catch(error){if(n===serial.current){setLoadError(error.message||'设备目录读取失败，请重试。');failure(error);}}finally{if(n===serial.current)setBusy(false);}}
  function update(transform){if(editable){setTemplateApplications([]);setDirectory(previous=>transform(structuredClone(previous)));}}
  function patch(values){
    if(!selected||!editable)return false;
    if(selection.list==='equipment'&&Object.hasOwn(values,'category')){
      const error=spatialCategoryError(selected,values.category);
      if(error){setMessage(error);return false;}
    }
    update(next=>{next[selection.list]=next[selection.list].map(item=>item[ids[selection.list]]===selection.id?{...item,...values}:item);return next;});
    return true;
  }
  function modifyEquipment(transform){if(selection?.list!=='equipment')return;update(next=>{next.equipment=next.equipment.map(item=>item.equipmentId===selection.id?transform(item):item);return next;});}
  function create(list){if(!editable || !directory)return;let item;
    if(list==='stations')item=createStation();else{const stationId=selected?.stationId || directory.stations[0]?.stationId;if(!stationId){setMessage('先新建站点，再建立区域或设备。');return;}item=list==='areas'?createArea(stationId,selection?.list==='areas'?selected.areaId:''):createEquipment(stationId,selection?.list==='areas'?selected.areaId:'');}
    update(next=>({...next,[list]:[...next[list],item]}));setSelection({list,id:item[ids[list]]});setMessage('新对象尚未保存，稳定身份已分配。');
  }
  async function finish(receipt,n){
    clearPendingEquipmentOperation(context,receipt.operationId);setUnknown(null);callbacks.current.onChanged?.(context.revisionId);
    try{const body=await client.draft(controller.current.signal);if(n!==serial.current)return;install(body);setMessage(`设备草稿已保存，发布后生效。目录版本 ${receipt.directoryRowVersion}。`);return body;}catch(error){if(n===serial.current){setConflict(true);setMessage('保存凭证已确认；重新读取目录失败，请读取最新目录后继续编辑。');if(error.status===401)callbacks.current.onSessionExpired?.();}}
  }
  async function save(updatedDirectory){
    if(!editable || !page || (!dirty&&!updatedDirectory))return;
    const saved=structuredClone(updatedDirectory??directory);
    const errors=validateDirectory(saved);if(errors.length){setMessage(errors.join(' '));return;}
    const operationId=newStableId('operation');
    if(!persistPendingEquipmentOperation(context,operationId)){setUnknown(readPendingEquipmentOperation(context));setMessage('无法保存待查证操作引用，请检查浏览器会话存储后重试。');return;}
    const n=begin();setUnknown({projectId:context.projectId,revisionId:context.revisionId,actorUserId:context.actorUserId,operationId});setMessage('正在保存设备草稿，保留本次操作 ID。');
    try{const receipt=await client.save(saved,page.rowVersion,page.revisionRowVersion,operationId,controller.current.signal,updatedDirectory?[]:templateApplications);if(n===serial.current)return await finish(receipt,n);}catch(error){const uncertain=error.status===0 || error.status===502 || error.status>=500;if(!uncertain){clearPendingEquipmentOperation(context,operationId);setUnknown(null);if(n===serial.current || [401,403,409].includes(error.status))failure(error);}else if(n===serial.current){setUnknown({projectId:context.projectId,revisionId:context.revisionId,actorUserId:context.actorUserId,operationId});setMessage('保存结果未知。请查询原操作，核验前不能继续保存。');}}finally{if(n===serial.current)setBusy(false);}
  }
  async function verify(){if(busy || !unknown)return;const pending=unknown,n=begin();try{const receipt=await client.operation(pending.operationId,controller.current.signal);if(n===serial.current)await finish(receipt,n);}catch(error){if(n===serial.current){if(error.status===404)setMessage('尚未找到原操作凭证，结果仍未确认。请稍后查询原操作。');else failure(error);}}finally{if(n===serial.current)setBusy(false);}}
  async function saveTemplateBatch(review){
    if(!editable||dirty||!page)return;const n=begin(),originalScope=catalogScope;
    try{
      const report=await executeProjectTemplateBatch(review,context,{client,signal:controller.current.signal,
        stillCurrent:()=>n===serial.current&&JSON.stringify([callbacks.current.projectId,callbacks.current.revisionId,callbacks.current.actorUserId,callbacks.current.epoch,callbacks.current.refreshVersion])===originalScope&&callbacks.current.visible!==false&&callbacks.current.editable,
        onProgress:value=>{if(n===serial.current)setTemplateBatchReport(value);},onPending:value=>{if(n===serial.current)setUnknown(value);}});
      if(n!==serial.current)return;
      if(report.pending){setMessage('本设备提交结果未知，批次已停止。只查询原设备操作；刷新不会继续后续设备。');return;}
      install(await client.draft(controller.current.signal));
      setMessage(report.error?'批次已停止；成功项已经保存，剩余设备未提交。请核对逐项结果并重新建立计划。':'逐设备目录与选定策略已全部保存；授权发布另行执行。');
      callbacks.current.onChanged?.(context.revisionId);
    }catch(error){if(n===serial.current)failure(error);}finally{if(n===serial.current)setBusy(false);}
  }
  async function loadPoints(more=false){if(busy || !page)return;setCheckEvidence(null);const n=begin();try{const body=await client.points(more?pointCursor:'',controller.current.signal);if(n!==serial.current)return;if(body.revisionRowVersion!==page.revisionRowVersion || more && body.revisionRowVersion!==pointVersion){setPoints([]);setPointCursor('');setPointVersion('');setConflict(true);setMessage('点表草稿版本已变化。本地设备输入已保留，请核对最新完整目录后重新编辑。');return;}setPoints(previous=>more?[...previous,...body.points]:body.points);setPointCursor(body.nextAfterPointId || '');setPointVersion(body.revisionRowVersion);setMessage('点表来自当前草稿；选择与槽类型、单位相同的逻辑点。');}catch(error){if(n===serial.current)failure(error);}finally{if(n===serial.current)setBusy(false);}}
  async function checkAllPoints(){
    if(busy||!page||conflict||unknown)return;setCheckEvidence(null);const n=begin();setPoints([]);setPointVersion('');setPointCursor('');
    try{let cursor='',all=[];do{const body=await client.points(cursor,controller.current.signal);if(n!==serial.current)return;if(body.revisionRowVersion!==page.revisionRowVersion){setConflict(true);throw Error('点表版本已变化，请先重新核对最新设备目录。');}all.push(...body.points);if(all.length>2000)throw Error('本轮完整检查最多2000点，请分批配置并核对绑定。');cursor=body.nextAfterPointId||'';}while(cursor);
      if(n!==serial.current)return;setPoints(all);setPointVersion(page.revisionRowVersion);setPointCursor('');setMessage(`已读取完整草稿点表（${all.length} 点），显示角色检查已更新。`);
    }catch(error){if(n===serial.current)failure(error);}finally{if(n===serial.current)setBusy(false);}
  }
  async function reviewMatchingPoints() {
    if (!editable || !context.visible || !page || !matchingPointIds || matchingRequest.current?.key===matchingKey) return;
    const previous = matchingPointReview?.cursor ? matchingPointReview : null;
    cancelMatchingReview();
    const request = new AbortController();
    const active = {key:matchingKey,controller:request};
    matchingRequest.current = active;
    setReviewingMatchingPoints(true);
    let timedOut = false;
    const timer = setTimeout(() => { timedOut = true; request.abort(); }, 30_000);
    setMessage('正在读取本批草稿测点…');
    try {
      const {bindingPage,...batch} = await readEquipmentPointReviewBatch({
        list: client.points, revisionRowVersion: page.revisionRowVersion,
        pointIds: matchingPointIds, previous, signal: request.signal,
      });
      if (matchingRequest.current !== active) return;
      setPointReview({...batch,key:matchingKey,page,client});
      if (bindingPage && (pointVersion !== page.revisionRowVersion || !bindingPage.cursor)) {
        setPoints(bindingPage.points);
        setPointCursor(bindingPage.cursor);
        setPointVersion(page.revisionRowVersion);
      }
      setMessage(batch.cursor ? '还有测点待读取。'
        : `已读取完整草稿点表（${batch.readCount} 点），显示角色检查已更新。`);
    } catch (error) {
      if (matchingRequest.current !== active) return;
      if ([401,403,409].includes(error.status)) failure(error);
      else if (error.status === 404) {
        failure(new Error('草稿点表已不可用，请重新读取设备目录。'));
        setPointReview(null);
        setConflict(true);
      } else {
        setPointReview(previous);
        setMessage(timedOut ? '本批读取超时，可从上次进度重试。'
          : error.status === 0 ? '本批读取中断，可从上次进度重试。'
            : `本批读取失败，可重试。${error.message ? ` ${error.message}` : ''}`);
      }
    } finally {
      clearTimeout(timer);
      if (matchingRequest.current === active) {
        matchingRequest.current = null;
        setReviewingMatchingPoints(false);
      }
    }
  }
  async function checkMonitoringSources(){
    if(busy||!page||conflict||unknown||!context.visible)return;
    const n=begin(),checkController=controller.current,signal=checkController.signal;checkingRef.current=checkController;let timedOut=false;
    const timer=setTimeout(()=>{timedOut=true;checkController.abort();},30000);
    setCheckEvidence(null);setPoints([]);setPointVersion('');setPointCursor('');setMessage('正在核验同版本草稿点表、通道及设备目录，最多每类2,000条。');
    try{
      const evidence=await readEquipmentCheckCatalog({equipment:client,channels:channelsClient,revisionId:context.revisionId,revisionRowVersion:page.revisionRowVersion,directoryRowVersion:page.rowVersion,signal});
      if(n!==serial.current)return;
      setPoints(evidence.points);setPointVersion(evidence.revisionRowVersion);setPointCursor('');setCheckEvidence({...evidence,scopeKey:catalogScope,client});setMessage('专用监视角色与采集来源核验完成。结果对应当前草稿定义，实际点流与对端接口须另行验证。');
    }catch(error){if(n===serial.current)failure(timedOut?new Error('来源核验超过30秒，本轮结果已清除，请重试。'):error.status===0?new Error('来源读取中断或单次请求超时，本轮核验结果已清除，请重试。'):error);}
    finally{clearTimeout(timer);if(checkingRef.current===checkController)checkingRef.current=null;if(n===serial.current)setBusy(false);}
  }
  const monitoringReports=useMemo(()=>directory?monitoringDirectoryChecks(directory,{points:context.visible&&directory.projectId===context.projectId&&page?.revisionId===context.revisionId&&pointVersion===page?.revisionRowVersion?points:[],channels:context.visible?usableEvidence?.channels||[]:[],pointsComplete:context.visible&&directory.projectId===context.projectId&&page?.revisionId===context.revisionId&&pointVersion===page?.revisionRowVersion&&!pointCursor,channelsComplete:context.visible&&!!usableEvidence}):[],[directory,points,pointVersion,pointCursor,usableEvidence,page,context.visible,context.projectId,context.revisionId]);
  const selectedMonitoring=monitoringReports.find(report=>report.device.equipmentId===selected?.equipmentId);
  function openMonitoringCheck(equipmentId){if(policyDirty)return;setSelection({list:'equipment',id:equipmentId});setTypeChange(null);requestAnimationFrame(()=>{detailRef.current?.focus({preventScroll:true});detailRef.current?.scrollIntoView({block:'start'});});}
  const field=(key,label,options={})=><label key={key}><span>{label}</span><>{key==='description'?<textarea value={selected[key]} maxLength={options.maximum || 2048} disabled={!editable} rows="3" onChange={event=>patch({[key]:event.target.value})}/>:<input value={selected[key]} maxLength={options.maximum || 128} disabled={!editable} onChange={event=>patch({[key]:event.target.value})}/>}</></label>;
  function chooseCardType(typeId){
    if(selected.cardTemplate)return;
    if(!typeId){setTypeChange({equipmentId:selected.equipmentId,typeId:'',from:selected.category,to:moduleFor(selected),name:'通用卡片',roles:[],added:[],retained:selected.slots});return;}
    setTypeChange({equipmentId:selected.equipmentId,typeId,...cardTypeChange(selected,typeId,points,{complete:!!pointVersion&&!pointCursor})});
  }
  const roleReport=selected&&selection.list==='equipment'&&!selected.auxiliaryMonitoring?cardBindingReport(selected,points,{complete:pointVersion===page?.revisionRowVersion&&!pointCursor}):[];
  function applyTypeChange(){
    if(!editable||!typeChange||selected?.equipmentId!==typeChange.equipmentId)return;
    try{if(!patch(typeChange.typeId?configureCardType(selected,typeChange.typeId):{category:typeChange.to,configurationStatus:'pending'}))return;setTypeChange(null);setMessage('类型调整已应用到本地草稿。请核对角色绑定并保存；现有槽、绑定和属性已保留。');}catch(error){setMessage(error.message);}
  }
  function addAttribute(){modifyEquipment(item=>({...item,attributeDefinitions:[...item.attributeDefinitions,{attributeId:newStableId('attribute'),name:'新属性',type:'text',unit:'',required:false,maxLength:256}]}));}
  function patchAttribute(id,values){modifyEquipment(item=>({...item,attributeDefinitions:item.attributeDefinitions.map(definition=>definition.attributeId===id?{...definition,...values}:definition)}));}
  function changeAttributeType(definition,type){setMessage('属性类型已修改，原值已从本地草稿移除，请按新类型重新填写。');modifyEquipment(item=>({...item,attributeDefinitions:item.attributeDefinitions.map(existing=>existing.attributeId===definition.attributeId?{attributeId:existing.attributeId,name:existing.name,type,unit:existing.unit,required:existing.required,...(type==='decimal'?{precision:2}:type==='text'?{maxLength:256}:type==='enum'?{enumOptions:[{key:'value1',label:'选项1'}]}:{})}:existing),attributeValues:item.attributeValues.filter(value=>value.attributeId!==definition.attributeId)}));}
  function attributeValue(definition){const record=selected.attributeValues.find(value=>value.attributeId===definition.attributeId),value=record?.value;const change=next=>modifyEquipment(item=>setAttributeValue(item,definition.attributeId,next));
    if(definition.type==='bool' || definition.type==='enum')return <select aria-label={`${definition.name}的值`} disabled={!editable} value={value===undefined?'':String(value)} onChange={event=>change(event.target.value===''?undefined:definition.type==='bool'?event.target.value==='true':event.target.value)}><option value="">未填写</option>{definition.type==='bool'?<><option value="false">假</option><option value="true">真</option></>:definition.enumOptions.map(option=><option key={option.key} value={option.key}>{option.label}</option>)}</select>;
    return <div className="pc-equipment-value"><input aria-label={`${definition.name}的值`} disabled={!editable} type={definition.type==='date'?'date':'text'} placeholder={definition.type==='datetime'?'2026-10-13T00:00:00.000Z':record?'':'未填写'} value={value ?? ''} onChange={event=>change(event.target.value)} maxLength={definition.type==='text'?(definition.maxLength || 256):64}/><button type="button" disabled={!editable || !record} onClick={()=>change(undefined)}>清空</button></div>;
  }
  function openEquipment(item){setSelection({list:'equipment',id:item.equipmentId});setTypeChange(null);setManagementOpen(true);requestAnimationFrame(()=>{detailRef.current?.focus({preventScroll:true});detailRef.current?.scrollIntoView({block:'start'});});}
  const centralRows=directory?.equipment.filter(item=>[item.name,item.code,directory.stations.find(station=>station.stationId===item.stationId)?.name].some(value=>String(value||'').toLocaleLowerCase().includes(equipmentSearch.trim().toLocaleLowerCase())))||[];
  const legacy = <section className={`pc-equipment-panel${renderWorkspace?'':' pc-module-page'}${central?' pc-central-equipment':''}`} aria-label="站点与设备草稿"><header className="pc-module-header"><div><h2>站点与设备</h2>{!central&&<p>组织业务设备，复用采集点位；支持手工定义和内置模板版本迁移。</p>}</div><div className="pc-equipment-actions"><button type="button" disabled={busy || dirty || !!unknown || policyDirty || !!policyReference || scopeDirty || !context.revisionId} onClick={()=>void load()}>刷新目录</button><button type="button" disabled={!editable || !dirty} onClick={()=>void save()}>保存设备草稿</button></div></header>
    <div className="pc-module-body pc-module-body--inset">
    {templateApplications.length>0&&<p role="status">本次目录保存同时原子应用 {templateApplications.length} 项已确认模板建议；其他目录编辑会取消同步建议，须重新预览。</p>}
    {message&&<p role="status" className={conflict || unknown?'pc-equipment-error':''}>{message}</p>}{page && <p className="pc-equipment-muted">草稿 {page.revisionId} · 修订版本 {page.revisionRowVersion} · 目录版本 {page.rowVersion}{dirty?' · 有未保存改动':''}</p>}
    {unknown && <EquipmentUnknownSave operationId={unknown.operationId} busy={busy} onVerify={()=>void verify()} onCopy={()=>{const clipboard=globalThis.navigator?.clipboard;if(!clipboard?.writeText){setMessage('请选中操作 ID 复制后保留。');return;}void clipboard.writeText(unknown.operationId).then(()=>setMessage('原保存操作 ID 已复制。')).catch(()=>setMessage('请选中操作 ID 复制后保留。'));}}/>}
    {templateBatchReport&&<section aria-label="工程模板逐设备提交结果"><h3>逐设备提交结果</h3><p>首错停止；成功项保留。刷新后仅核验原未知操作，不自动继续。</p><table><thead><tr><th>设备</th><th>结果</th><th>原操作</th><th>说明</th></tr></thead><tbody>{templateBatchReport.items.map(item=><tr key={item.equipmentId}><td>{item.name}</td><td>{{confirmed:'已保存',unknown:'结果未知',rejected:'已停止',notSubmitted:'未提交'}[item.status]}</td><td><code>{item.operationId}</code></td><td>{item.message}</td></tr>)}</tbody></table></section>}
    {(dirty || conflict) && !unknown && <button type="button" disabled={busy||policyDirty} onClick={()=>void load()}>放弃本地改动并读取最新目录</button>}
    {central && <>
      {loadError && <p className="pc-central-equipment-state pc-equipment-error" role="alert">{loadError}</p>}
      {busy && !directory && !loadError && <p className="pc-central-equipment-state" role="status">正在读取设备目录…</p>}
      {directory && !loadError && <><div className="pc-central-equipment-toolbar"><label><span className="pc-central-equipment-sr">搜索设备</span><input aria-label="搜索设备" placeholder="搜索名称或关键字" value={equipmentSearch} onChange={event=>setEquipmentSearch(event.target.value)}/></label><div><button type="button" disabled={!editable} onClick={()=>{create('stations');setManagementOpen(true);}}>新建站点</button><button type="button" disabled={!editable||!directory.stations.length} onClick={()=>{create('equipment');setManagementOpen(true);}}>新建设备</button></div></div>
        {!context.editable && <p className="pc-central-equipment-state">当前目录为只读，编辑操作不可用。</p>}
        <div className="pc-central-equipment-table"><table><thead><tr><th>设备名称</th><th>所属站点</th><th>设备编号</th><th>已绑定点数</th><th>配置状态</th><th>操作</th></tr></thead><tbody>{centralRows.map(item=><tr key={item.equipmentId}><td>{item.name||'—'}</td><td>{directory.stations.find(station=>station.stationId===item.stationId)?.name||'—'}</td><td>{item.code||'—'}</td><td>{new Set(item.pointBindings.map(binding=>binding.pointId).filter(Boolean)).size}</td><td>{item.configurationStatus==='ready'?'已组态':'待组态'}</td><td><button type="button" disabled={policyDirty||!!policyReference} onClick={()=>openEquipment(item)}>{context.editable?'查看 / 编辑':'查看'}</button></td></tr>)}</tbody></table>{!centralRows.length && <p className="pc-central-equipment-empty">{equipmentSearch.trim()?'没有匹配的设备':'暂无设备，可先新建站点和设备。'}</p>}</div></>}
      {directory && <button className="pc-central-equipment-management" type="button" aria-expanded={managementOpen} onClick={()=>setManagementOpen(open=>!open)}>{managementOpen?'收起站点、区域和高级配置':'站点、区域和高级配置'}</button>}
    </>}
    <div hidden={central&&!managementOpen}>
    {directory&&page&&context.visible&&<EquipmentScopeEditor context={context} directory={directory} revisionRowVersion={page.revisionRowVersion}
      editable={!!baseEditable&&!dirty&&!policyDirty&&!policyReference} onPendingChange={setScopeDirty}
      onSaved={()=>{callbacks.current.onChanged?.(context.revisionId);void load();}}/>}
    {directory&&<ProjectTemplateEditor directory={directory} selected={selection?.list==='equipment'?selected:null} editable={editable} context={context} revisionRowVersion={page?.revisionRowVersion} savedPage={page} scopeKey={catalogScope} onChange={(next,applications=[])=>{update(()=>next);setTemplateApplications(applications);}} onBatchCommit={saveTemplateBatch}/>}
    {directory&&<AuxiliaryConfiguration directory={directory} revisionId={context.revisionId} editable={editable} onChange={next=>update(()=>next)}/>}
    {directory&&context.visible&&page?.projectId===context.projectId&&page.revisionId===context.revisionId&&<MonitoringDirectoryChecks key={`${context.projectId}:${context.revisionId}`} reports={monitoringReports} directory={directory} busy={busy} canCheck={!conflict&&!unknown&&!policyDirty} evidence={usableEvidence} onCheck={()=>void checkMonitoringSources()} onOpen={openMonitoringCheck}/>}
    {directory&&context.visible&&page?.projectId===context.projectId&&page.revisionId===context.revisionId&&<MonitoringImport directory={directory} evidence={usableEvidence} editable={editable} scopeKey={catalogScope} onCheck={()=>void checkMonitoringSources()} onApply={next=>{update(()=>next);setTypeChange(null);setMessage('接入清单已应用到本地待组态草稿。核对后保存设备草稿并发布。');}}/>}
    {directory&&policyDevice&&<>
      <TemplatePolicyEditor key={`policy:${policyDevice.equipmentId}:${catalogScope}`} device={policyDevice} directory={directory} context={context} revisionRowVersion={page.revisionRowVersion} editable={!!baseEditable&&!dirty} onPendingChange={setPolicyDirty} onDenied={failure} onSaved={receipt=>{setPolicyDirty(false);setPolicyReference(null);if(receipt.mode==='refresh')callbacks.current.onPolicyRefreshed?.(context.revisionId);else callbacks.current.onPolicyChanged?.(context.revisionId,receipt.mode);void load();}}/>
    </>}
    {directory && <div className="pc-equipment-layout"><aside aria-label="站点区域设备目录"><div className="pc-equipment-actions"><button type="button" disabled={!editable} onClick={()=>create('stations')}>新建站点</button><button type="button" disabled={!editable || !directory.stations.length} onClick={()=>create('areas')}>新建区域</button><button type="button" disabled={!editable || !directory.stations.length} onClick={()=>create('equipment')}>新建设备</button></div>
      {directory.stations.map(station=><div className="pc-equipment-station" key={station.stationId}><button type="button" className={selection?.id===station.stationId?'is-selected':''} disabled={policyDirty||!!policyReference} onClick={()=>setSelection({list:'stations',id:station.stationId})}>{station.name}</button>{directory.areas.filter(area=>area.stationId===station.stationId).sort((a,b)=>a.sortOrder-b.sortOrder || a.areaId.localeCompare(b.areaId)).map(area=><button type="button" key={area.areaId} className={selection?.id===area.areaId?'is-selected':''} disabled={policyDirty||!!policyReference} onClick={()=>setSelection({list:'areas',id:area.areaId})}><span>{areaTypes[area.type]} · {area.name}</span><small>{equipmentLocation(directory,{stationId:area.stationId,areaId:area.parentAreaId})}</small></button>)}{directory.equipment.filter(item=>item.stationId===station.stationId).map(item=><button type="button" key={item.equipmentId} className={selection?.id===item.equipmentId?'is-selected':''} disabled={policyDirty||!!policyReference} onClick={()=>setSelection({list:'equipment',id:item.equipmentId})}><span>{item.name}</span><small>{equipmentLocation(directory,item)} · {item.configurationStatus==='ready'?'已组态':'待组态'}</small></button>)}</div>)}{!directory.stations.length && <p className="pc-equipment-muted">尚无站点。旧逻辑点保持原有采集与身份。</p>}
    </aside><div className="pc-equipment-details" ref={detailRef} tabIndex={-1}>{selected?<><h3>{selection.list==='stations'?'站点':selection.list==='areas'?'区域':'设备'}详情</h3><div className="pc-equipment-fields">{field('name','名称')}{!(context.hideEquipmentCode&&selection.list==='equipment')&&field('code','编码')}{field('description','说明',{maximum:2048})}{selection.list!=='stations' && <label><span>站点</span><select aria-label="站点" value={selected.stationId} disabled={!editable} onChange={event=>patch({stationId:event.target.value,...(selection.list==='areas'?{parentAreaId:''}:{areaId:''})})}>{directory.stations.map(station=><option key={station.stationId} value={station.stationId}>{station.name}</option>)}</select></label>}{selection.list==='areas' && <><label><span>区域类型</span><select aria-label="区域类型" value={selected.type} disabled={!editable} onChange={event=>patch({type:event.target.value})}>{Object.entries(areaTypes).map(([key,label])=><option key={key} value={key}>{label}</option>)}</select></label><label><span>父区域</span><select aria-label="父区域" value={selected.parentAreaId} disabled={!editable} onChange={event=>patch({parentAreaId:event.target.value})}><option value="">站点下一级</option>{directory.areas.filter(area=>area.stationId===selected.stationId && area.areaId!==selected.areaId).map(area=><option key={area.areaId} value={area.areaId}>{area.name}</option>)}</select></label><label><span>排序</span><input type="number" min="-1000000" max="1000000" value={selected.sortOrder} disabled={!editable} onChange={event=>patch({sortOrder:Number(event.target.value)})}/></label></>}{selection.list==='equipment' && <><label><span>业务模块</span><select aria-label="设备业务模块" value={monitoringProfile(selected.auxiliaryMonitoring?.profileId)?.module||cardDefinitionForCategory(selected.category)?.module||(auxiliaryModules.some(module=>module.id===selected.category)?selected.category:'custom')} disabled={!editable||!!selected.auxiliaryMonitoring||!!selected.cardTemplate} onChange={event=>{if(event.target.value!=='custom')patch({category:event.target.value});}}>{auxiliaryModules.map(module=><option key={module.id} value={module.id}>{module.label}</option>)}<option value="custom">其他类别（保留原标识）</option></select></label><label><span>设备卡片类型</span><select aria-label="设备卡片类型" value={cardDefinitionForCategory(selected.category)?.id||''} disabled={!editable||!!selected.auxiliaryMonitoring||!!selected.cardTemplate} onChange={event=>chooseCardType(event.target.value)}><option value="">通用卡片</option>{cardDefinitions.map(type=><option key={type.id} value={type.id}>{type.name}</option>)}</select></label>{selected.cardTemplate?<label>类别标识<input readOnly value={selected.category}/></label>:field('category','类别标识',{maximum:64})}<label><span>所在区域</span><select aria-label="所在区域" value={selected.areaId} disabled={!editable} onChange={event=>patch({areaId:event.target.value})}><option value="">直接挂站点</option>{directory.areas.filter(area=>area.stationId===selected.stationId).map(area=><option key={area.areaId} value={area.areaId}>{area.name}</option>)}</select></label><label><span>组态状态</span><select aria-label="组态状态" value={selected.configurationStatus} disabled={!editable} onChange={event=>patch({configurationStatus:event.target.value})}><option value="pending">待组态</option><option value="ready">已组态（校验必填项）</option></select></label></>}</div>
      {selection.list==='equipment' && <>
      <CardTemplateEditor key={`${selected.equipmentId}:${catalogScope}`} device={selected} editable={editable} scopeKey={`${catalogScope}:${context.visible}`} onChange={next=>{modifyEquipment(()=>next);setTypeChange(null);}}/>
      {!selected.cardTemplate&&<MonitoringEditor key={selected.equipmentId} device={selected} directory={directory} editable={editable} onChange={next=>{modifyEquipment(()=>next);setTypeChange(null);setMessage('专用监视配置已修改，请核对后保存草稿并发布。');}}/>}
      {typeChange?.equipmentId===selected.equipmentId&&<section className="pc-card-change" aria-label="设备类型调整预览"><h4>类型调整预览 · {typeChange.name}</h4><p><code>{typeChange.from}</code> → <code>{typeChange.to}</code></p><p>新增 {typeChange.added.length} 个角色槽；保留 {selected.pointBindings.length} 条原绑定、全部属性和 {typeChange.retained.length} 个其他槽。不会自动绑定或删除逻辑点。</p><ul>{typeChange.roles.map(role=><li key={role.id}>{role.name}（{role.required?'必选':'选配'}）：{role.status}{role.pointId&&` · ${role.pointId}`}</li>)}</ul><button type="button" disabled={!editable} onClick={applyTypeChange}>应用类型调整到本地草稿</button><button type="button" onClick={()=>setTypeChange(null)}>取消调整</button></section>}
      <section className="pc-card-checks" aria-label="设备显示角色检查"><div className="pc-equipment-subheading"><h4>显示角色与绑定检查</h4><button type="button" disabled={busy||conflict||!!unknown||policyDirty} onClick={()=>void (selectedMonitoring?checkMonitoringSources():checkAllPoints())}>检查全部角色绑定</button></div><p>{selected.auxiliaryMonitoring?'显示角色以本设备的专用监视配置为准。':cardDefinitionForCategory(selected.category)?`${cardDefinitionForCategory(selected.category).name} · ${selected.cardTemplate?'已锁定模板':'旧固定定义'} v${cardDefinitionForCategory(selected.category).version}`:'通用卡片 · 按手工槽显示'}</p>{selectedMonitoring&&<MonitoringRoleChecks report={selectedMonitoring}/>} {roleReport.length>0&&<><p>{roleReport.filter(role=>role.issue).length} 项需要核对。{pointVersion===page.revisionRowVersion&&!pointCursor?'已读取完整草稿点表。':'未读取完整草稿点表，未读到的绑定点标记为尚未核验。'}</p><table><thead><tr><th>显示角色</th><th>要求</th><th>绑定点</th><th>检查结果</th></tr></thead><tbody>{roleReport.map(role=><tr key={role.id}><td>{role.name}</td><td>{role.required?'必选':'选配'} · {role.type==='analog'?'模拟量':'单点状态'} {role.units.join(' / ')}</td><td>{role.pointName||role.pointId||'—'}</td><td>{role.status}</td></tr>)}</tbody></table></>}</section>
      <div className="pc-equipment-subheading"><h4>静态属性</h4><button disabled={!editable || selected.attributeDefinitions.length>=128} type="button" onClick={addAttribute}>添加属性</button></div>{selected.attributeDefinitions.map(definition=><div className="pc-equipment-card" key={definition.attributeId}><div className="pc-equipment-fields"><label>名称<input disabled={!editable} value={definition.name} maxLength="128" onChange={event=>patchAttribute(definition.attributeId,{name:event.target.value})}/></label><label>类型<select aria-label="类型" disabled={!editable} value={definition.type} onChange={event=>changeAttributeType(definition,event.target.value)}>{Object.entries(attributeTypes).map(([key,label])=><option key={key} value={key}>{label}</option>)}</select></label><label>单位<input disabled={!editable} value={definition.unit} maxLength="64" onChange={event=>patchAttribute(definition.attributeId,{unit:event.target.value})}/></label><label className="pc-equipment-check"><input type="checkbox" checked={definition.required} disabled={!editable} onChange={event=>patchAttribute(definition.attributeId,{required:event.target.checked})}/>必填</label>{definition.type==='decimal' && <label>小数位<input disabled={!editable} type="number" min="0" max="18" value={definition.precision ?? 0} onChange={event=>patchAttribute(definition.attributeId,{precision:Number(event.target.value)})}/></label>}{definition.type==='text' && <label>最大长度<input disabled={!editable} type="number" min="1" max="4096" value={definition.maxLength ?? 256} onChange={event=>patchAttribute(definition.attributeId,{maxLength:Number(event.target.value)})}/></label>}<label>属性值{attributeValue(definition)}</label></div>{definition.type==='enum' && <div className="pc-equipment-enums">{definition.enumOptions.map((option,index)=><div key={index}><input aria-label="枚举稳定键" value={option.key} disabled={!editable} onChange={event=>patchAttribute(definition.attributeId,{enumOptions:definition.enumOptions.map((entry,i)=>i===index?{...entry,key:event.target.value}:entry)})}/><input aria-label="枚举文字" value={option.label} disabled={!editable} onChange={event=>patchAttribute(definition.attributeId,{enumOptions:definition.enumOptions.map((entry,i)=>i===index?{...entry,label:event.target.value}:entry)})}/><button disabled={!editable || definition.enumOptions.length<=1} type="button" onClick={()=>patchAttribute(definition.attributeId,{enumOptions:definition.enumOptions.filter((_,i)=>i!==index)})}>移除选项</button></div>)}<button disabled={!editable || definition.enumOptions.length>=128} type="button" onClick={()=>patchAttribute(definition.attributeId,{enumOptions:[...definition.enumOptions,{key:newStableId('enum'),label:'新选项'}]})}>添加枚举选项</button></div>}<button disabled={!editable} type="button" onClick={()=>modifyEquipment(item=>({...item,attributeDefinitions:item.attributeDefinitions.filter(entry=>entry.attributeId!==definition.attributeId),attributeValues:item.attributeValues.filter(entry=>entry.attributeId!==definition.attributeId)}))}>移除属性及草稿值</button></div>)}
      <div className="pc-equipment-subheading"><h4>点位槽与绑定</h4><button disabled={!editable || selected.slots.length>=128} type="button" onClick={()=>modifyEquipment(item=>({...item,slots:[...item.slots,{slotId:newStableId('slot'),name:'新点位槽',allowedPointTypes:['single_point'],unit:'',required:false}]}))}>添加点位槽</button><button disabled={busy || conflict || !!unknown || policyDirty} type="button" onClick={()=>void loadPoints()}>读取草稿点表</button>{pointCursor && <button disabled={busy || conflict || !!unknown || policyDirty} type="button" onClick={()=>void loadPoints(true)}>读取下一页点表</button>}</div><p className="pc-equipment-muted">绑定复用同一逻辑点；解除绑定保留原点、采集和历史。当前已读取 {points.length} 个点。</p>
      {selected.slots.map(slot=>{const binding=selected.pointBindings.find(item=>item.slotId===slot.slotId);const compatible=compatiblePoints(slot,points);return <div className="pc-equipment-card" key={slot.slotId}><div className="pc-equipment-fields"><label>槽名称<input disabled={!editable} value={slot.name} maxLength="128" onChange={event=>modifyEquipment(item=>({...item,slots:item.slots.map(entry=>entry.slotId===slot.slotId?{...entry,name:event.target.value}:entry)}))}/></label><label>单位<input disabled={!editable} value={slot.unit} maxLength="64" onChange={event=>modifyEquipment(item=>({...item,slots:item.slots.map(entry=>entry.slotId===slot.slotId?{...entry,unit:event.target.value}:entry)}))}/></label><label className="pc-equipment-check"><input type="checkbox" disabled={!editable} checked={slot.required} onChange={event=>modifyEquipment(item=>({...item,slots:item.slots.map(entry=>entry.slotId===slot.slotId?{...entry,required:event.target.checked}:entry)}))}/>必填</label><label>绑定逻辑点<select aria-label="绑定逻辑点" disabled={!editable || pointVersion!==page.revisionRowVersion} value={binding?.pointId || ''} onChange={event=>modifyEquipment(item=>bindPoint(item,slot.slotId,event.target.value))}><option value="">未绑定</option>{binding && !compatible.some(point=>point.id===binding.pointId) && <option value={binding.pointId}>{binding.pointId}（尚未在当前页核验）</option>}{compatible.map(point=><option key={point.id} value={point.id}>{point.name} · {pointTypes[point.type]} · {point.unit || '无单位'} · {point.id}</option>)}</select></label></div><fieldset disabled={!editable}><legend>允许点类型</legend>{Object.entries(pointTypes).map(([type,label])=><label className="pc-equipment-check" key={type}><input type="checkbox" checked={slot.allowedPointTypes.includes(type)} onChange={event=>modifyEquipment(item=>({...item,slots:item.slots.map(entry=>entry.slotId===slot.slotId?{...entry,allowedPointTypes:event.target.checked?[...entry.allowedPointTypes,type]:entry.allowedPointTypes.filter(value=>value!==type)}:entry)}))}/>{label}</label>)}</fieldset><button disabled={!editable} type="button" onClick={()=>modifyEquipment(item=>({...item,slots:item.slots.filter(entry=>entry.slotId!==slot.slotId),pointBindings:item.pointBindings.filter(entry=>entry.slotId!==slot.slotId)}))}>移除槽及草稿绑定</button></div>})}</>}
      <details><summary>稳定身份与并发版本</summary><code>{selected[ids[selection.list]]}</code><p>名称和位置改变不会更换身份。提交同时核验工程修订与设备目录版本。</p></details></>:<p className="pc-equipment-muted">选择目录对象查看或编辑。</p>}</div></div>}
    </div>
    </div>
  </section>;
  return renderWorkspace?renderWorkspace({directory,page,selected,selection,dirty,busy,conflict,unknown,message,editable,policyDirty,policyReference,scopeDirty,points,pointCursor,pointVersion,matchingKey,matchingPointReview,reviewingMatchingPoints,reviewMatchingPoints,cancelMatchingReview,load,save,verify,create,patch,update,modifyEquipment,chooseCardType,typeChange,applyTypeChange,roleReport,selectedMonitoring,checkMonitoringSources,loadPoints,setSelection,setMessage},legacy):legacy;
}
