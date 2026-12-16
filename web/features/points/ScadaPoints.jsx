import React, {useEffect, useId, useLayoutEffect, useMemo, useRef, useState} from 'react';
import {PointList, PointDetail, PointEditor} from '@powercomm/point-ui/v1';
import {defaultPoint} from '@powercomm/point-ui/model';
import {createScadaPointClient} from './scada-client.mjs';
import {createLocalPointClient} from './local-client.mjs';
import {beginLocalForwardOperation} from '../project/local-forward-operation.mjs';
import {savePointUnits} from './bulk-units.mjs';
import {saveSwitchStates} from './bulk-switch-states.mjs';
import {savePointHistory} from './bulk-history.mjs';
import {UnboundPointEditor} from './UnboundPointEditor.jsx';
import {PointPasteDialog} from './PointPasteDialog.jsx';
import {readPointPaste} from './point-paste.mjs';
import {PointEditorContainer,PointMaintenanceToolbar} from './PointMaintenanceLayout.jsx';
import {CompactPointEditor} from './CompactPointEditor.jsx';
import {EngineeringAcquisitionControlPoints} from './EngineeringAcquisitionControlPoints.jsx';
import {LocalAcquisitionControlPoints} from './LocalAcquisitionControlPoints.jsx';
import {canInsertPoint,createPointEntry,maintenancePointKind,maintenancePointKinds,maintenancePointTypeLabel,suggestedPointAddress} from './point-entry.mjs';
import {createDataClient} from '../data/client.mjs';
import {displayPointUnit,loadPublishedReadings,resolvePublishedPoints} from './published-readings.mjs';
import {createPublishedPageClient} from '../project/published-client.mjs';
import {CalculationEditor} from '../calculations/CalculationEditor.jsx';
import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import {PointTypeTabs,fourRemotePointTabs} from '../../shared/ui/PointTypeTabs.jsx';
import {PointNameResizeHandle,pointTableWidth,usePointSequenceColumn} from '../../shared/ui/PointNameResizeHandle.jsx';
import {Badge, Dialog, Icon} from '../../shared/ui/engineering-ui.jsx';
import '../../shared/ui/point-maintenance.css';
const engineeringPointTabs = [...fourRemotePointTabs, ['other', '遥脉']];
const idPattern = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/;
const clone = value => structuredClone(value);
export function ScadaPoints({context, embedded = false, fixedChannelId, onEditorChange, drawer = false, channelOptions = [], selectedPointKind, onPointKindChange}) {
  const published = !!context.published;
  const hideRowActions=drawer&&(published||context.localReadOnly);
  const engineeringControl=drawer&&!context.localForward&&['auxiliary','central'].includes(context.business);
  const unified=drawer&&(!!context.localForward||engineeringControl);
  const canRead = published || context.editable;
  const [revisionId, setRevisionId] = useState(context.revisionId || '');
  const [channelId, setChannelId] = useState('');
  const [page, setPage] = useState(null);
  const [pageSize,setPageSize]=useState(50);
  const pageNumberRef=useRef(1),tableWrapRef=useRef(null);
  const [pointNameWidth,setPointNameWidth]=useState(null);
  const sequenceColumn=usePointSequenceColumn(context.localForward);
  const [selected, setSelected] = useState('');
  const [editor, setEditor] = useState(null);
  const [editing, setEditing] = useState(false);
  const [paste,setPaste]=useState(null),[pasteType,setPasteType]=useState('single_point');
  const [pasteUnknown,setPasteUnknown]=useState(null);
  const [editorAdvanced,setEditorAdvanced]=useState(false);
  const [insertReference,setInsertReference]=useState(null);
  const [addressSuggestions,setAddressSuggestions]=useState(null),[occupiedAddresses,setOccupiedAddresses]=useState(null);
  const [deletion,setDeletion]=useState(null);
  const [publishedReadings,setPublishedReadings]=useState({});
  const [unitSelection,setUnitSelection]=useState([]),[bulkUnit,setBulkUnit]=useState(''),[bulkOpen,setBulkOpen]=useState(false);
  const [bulkHistoryOpen,setBulkHistoryOpen]=useState(false),[bulkHistoryEnabled,setBulkHistoryEnabled]=useState(true);
  const [bulkStateOpen,setBulkStateOpen]=useState(false),[zeroIsOpen,setZeroIsOpen]=useState(null),[bulkOpenValue,setBulkOpenValue]=useState(''),[bulkClosedValue,setBulkClosedValue]=useState('');
  const [busy, setBusy] = useState(false);
  const [search, setSearch] = useState('');
  const [appliedSearch, setAppliedSearch] = useState('');
  const [internalPointKind,setInternalPointKind]=useState(unified?'signal':'');
  const selectableKinds=engineeringControl||context.localForward?engineeringPointTabs:fourRemotePointTabs;
  const managedKind=unified&&selectableKinds.some(([id])=>id===selectedPointKind)?selectedPointKind:undefined;
  const pointKind=managedKind??internalPointKind;
  const setPointKind=managedKind===undefined?setInternalPointKind:onPointKindChange;
  const [targetEditing,setTargetEditing]=useState(false);
  const controlKind=unified&&['control','setpoint'].includes(pointKind);
  const [availableKinds,setAvailableKinds]=useState([]);
  const typeTabsId=useId(),formId=useId(),searchInput=useRef(null),restoreScroll=useRef(null);
  const [verificationOpen, setVerificationOpen] = useState(false);
  const [unknownPoint,setUnknownPoint]=useState(null),[readback,setReadback]=useState(null);
  const focusAfterSave = useRef('');
  const refreshButton = useRef(null);
  const [message, setMessage] = useState('填写草稿修订 ID，读取点表后可新增或编辑逻辑点。');
  const [failure, setFailure] = useState(false);
  const sequence = useRef(0), controller = useRef(null), lastCursor = useRef('');
  const client = useMemo(() => context.localForward?createLocalPointClient(context):createScadaPointClient(context), [context.projectId, context.csrfToken,context.localForward,context.pointStage]);
  const publishedClient = useMemo(() => published ? createPublishedPageClient({projectId:context.projectId,revisionId:context.revisionId}) : null,
    [published,context.projectId,context.revisionId]);
  useEffect(()=>{
    setPublishedReadings({});
    if(context.localForward||!drawer||!context.activeRevisionId||!page?.points.length)return undefined;
    const abort=new AbortController();let timer,expiry,live=true,metadata=null,metadataAt=0;
    const dataClient=createDataClient({projectId:context.projectId,purpose:'realtime'});
    const refresh=async()=>{try{
      if(!metadata||Date.now()-metadataAt>=60000){metadata=await resolvePublishedPoints(dataClient,{projectId:context.projectId,revisionId:context.activeRevisionId,points:page.points,afterPointId:page.afterPointId||''},abort.signal);metadataAt=Date.now();}
      const result=await loadPublishedReadings(dataClient,{revisionId:context.activeRevisionId,metadata},abort.signal);
      if(live){setPublishedReadings(result);clearTimeout(expiry);expiry=setTimeout(()=>{if(live)setPublishedReadings({});},15000);}
    }catch(reason){metadata=null;if(live){setPublishedReadings({});if(reason.status===401)context.onSessionExpired?.();}}
    finally{if(live)timer=setTimeout(refresh,10000);}};
    void refresh();return()=>{live=false;clearTimeout(timer);clearTimeout(expiry);abort.abort();};
  },[drawer,context.projectId,context.activeRevisionId,context.epoch,page,context.localForward]);
  const effectiveRevisionId = embedded ? context.revisionId || '' : revisionId;
  const effectiveChannelId = fixedChannelId === undefined ? channelId : fixedChannelId;
  const scope = useMemo(() => ({}), [context.projectId, context.csrfToken, context.epoch, context.editable,
    effectiveRevisionId, effectiveChannelId]);
  const activeScope = useRef(scope);
  activeScope.current = scope;
  const previousContext = useRef(null);
  const editorChange = useRef(onEditorChange);
  editorChange.current = onEditorChange;
  function cancel() {sequence.current++; controller.current?.abort(); setBusy(false);}
  useEffect(() => () => {sequence.current++; controller.current?.abort(); editorChange.current?.(false);}, []);
  useEffect(() => {editorChange.current?.(!!editor || !!deletion || !!paste || bulkOpen || bulkHistoryOpen || bulkStateOpen || targetEditing);}, [!!editor, !!deletion, !!paste, bulkOpen, bulkHistoryOpen, bulkStateOpen,targetEditing]);
  useEffect(() => {
    const next = {projectId: context.projectId, csrfToken: context.csrfToken, epoch: context.epoch,
      revisionId: context.revisionId || '', embedded, fixedChannelId, published};
    const previous = previousContext.current;
    const scopeChanged = !previous || Object.keys(next).some(key => next[key] !== previous[key]);
    previousContext.current = next;
    cancel(); setPage(null);
    if (scopeChanged) {
      restoreScroll.current=null;lastCursor.current = '';pageNumberRef.current=1; setRevisionId(next.revisionId); setChannelId('');
      setEditor(null);setInsertReference(null);setPaste(null);setPasteUnknown(null); setEditing(false); setSelected(''); setSearch(''); setAppliedSearch(''); setVerificationOpen(false);
      if(managedKind===undefined)setInternalPointKind(unified?'signal':'');setAvailableKinds([]);
      setUnknownPoint(null);setReadback(null);setUnitSelection([]);setBulkOpen(false);setBulkHistoryOpen(false);setBulkStateOpen(false);
      setDeletion(null);
    }
    const nextKind=scopeChanged?(managedKind??(unified?'signal':'')):pointKind;
    if (embedded && idPattern.test(next.revisionId) && !(unified&&['control','setpoint'].includes(nextKind))) {
      // A refresh keeps the current batch and unsaved editor for conflict review.
      void load(false, scopeChanged, true, next.revisionId, fixedChannelId ?? '', scopeChanged ? '' : appliedSearch,
        {kind:nextKind});
    }
    return () => {sequence.current++; controller.current?.abort();};
  }, [context.projectId, context.csrfToken, context.epoch, context.revisionId,
    context.refreshVersion, context.editable, embedded, fixedChannelId, published]);
  function begin() {controller.current?.abort(); controller.current = new AbortController(); setBusy(true); setFailure(false); return ++sequence.current;}
  function error(reason) {
    if (reason.status === 401) {context.onSessionExpired(); return;}
    setFailure(true);
    setMessage(drawer&&reason.code==='AUTH_BUSY'?'点表读取繁忙，请重新读取。':reason.code==='DRAFT_POINT_REFERENCED' ? reason.message : reason.status === 409 ? editor?'草稿或点位已被修改，编辑内容已保留。请重新读取并核对后再保存。':'点表版本已变化，请重新读取后继续。' : reason.message || '结果未知，请重新读取点表核验。');
  }
  function readPoints(id,{pageNumber=1,afterPointId='',channelId='',text='',size=pageSize,kind=pointKind,expectedRevisionRowVersion}={},signal){
    if (publishedClient) return publishedClient.read({pageNumber,limit:size,channelId,text,kind,expectedRevisionRowVersion},signal);
    return embedded?client.page(id,{pageNumber,pageSize:size,channelId,text,...(drawer?{kind,measurementFamily:unified&&!context.localForward}:{}),expectedRevisionRowVersion},signal):client.list(id,{afterPointId,channelId,text},signal);
  }
  async function readMaintenancePage(id, options, signal) {
    let version;
    const kinds=[];
    // The published configuration API admits only one request at a time.
    for(const entry of maintenancePointKinds) {
      signal.throwIfAborted();
      const count=await readPoints(id,{channelId:options.channelId,kind:entry[0],size:1,expectedRevisionRowVersion:version},signal);
      version=count.revisionRowVersion;
      if(count.totalCount>0)kinds.push(entry);
    }
    const kind=kinds.some(([key])=>key===options.kind)?options.kind:kinds[0]?.[0]||'';
    const result=await readPoints(id,{...options,kind,afterPointId:'',
      pageNumber:kind===options.kind?options.pageNumber:1,expectedRevisionRowVersion:version},signal);
    return {result,kind,kinds};
  }
  function applyMaintenanceTypes({kind,kinds}) {
    setPointKind(kind);
    setAvailableKinds(kinds);
  }
  useLayoutEffect(()=>{
    if(tableWrapRef.current&&!restoreScroll.current)tableWrapRef.current.scrollTop=0;
  },[page?.pageNumber,page?.pageSize]);
  useLayoutEffect(()=>{
    if(!page||!tableWrapRef.current)return;
    const saved=restoreScroll.current;
    if(saved?.scope===scope){
      if(page.pageNumber===saved.pageNumber){tableWrapRef.current.scrollTop=saved.top;tableWrapRef.current.scrollLeft=saved.left;}
      restoreScroll.current=null;
    }
  },[page,scope]);
  async function load(more = false, first = false, automatic = false,
    requestedRevisionId = effectiveRevisionId, requestedChannelId = effectiveChannelId, requestedText = appliedSearch, options = {}) {
    if (!canRead || (!automatic && busy)) return;
    if (!idPattern.test(requestedRevisionId) || (requestedChannelId && !idPattern.test(requestedChannelId))) {
      setFailure(true); setMessage('请填写有效的草稿修订 ID 和可选通道 ID。'); return;
    }
    const requestScope = scope;
    const serial = begin();
    try {
      const afterPointId = first ? '' : more ? page.nextAfterPointId : page?.afterPointId || lastCursor.current;
      const target=options.pageNumber??(first?1:more?(page?.pageNumber||pageNumberRef.current)+1:page?.pageNumber||pageNumberRef.current);
      const query={afterPointId,channelId:requestedChannelId,text:requestedText,pageNumber:target,
        size:options.size??pageSize,kind:options.kind??pointKind,expectedRevisionRowVersion:options.navigation?page?.revisionRowVersion:undefined};
      const signal=controller.current.signal;
      const maintenance=drawer&&!unified&&(automatic||!page&&!availableKinds.length||options.refreshKinds)
        ?await readMaintenancePage(requestedRevisionId,query,signal):null;
      const result=maintenance?.result??await readPoints(requestedRevisionId,query,signal);
      if (serial !== sequence.current || requestScope !== activeScope.current) return;
      if (more && result.revisionRowVersion !== page.revisionRowVersion) {
        lastCursor.current = ''; setPage(null); throw new Error('草稿版本已变化，请重新读取第一页。');
      }
      if(maintenance)applyMaintenanceTypes(maintenance);
      const cursor=embedded?result.afterPointId:afterPointId;lastCursor.current=cursor;if(embedded)pageNumberRef.current=result.pageNumber;setPage({...result,afterPointId:cursor});setUnitSelection([]);
      setMessage(embedded ? '本页点表已刷新。' : `已读取草稿版本 ${result.revisionRowVersion}。输入绑定和历史策略在发布后才生效。`);
    } catch (reason) {if (serial === sequence.current && requestScope === activeScope.current) {setPage(null); error(reason);}}
    finally {if (serial === sequence.current && requestScope === activeScope.current) setBusy(false);}
  }
  async function save(point) {
    if (!page || busy || !context.editable || unknownPoint) return;
    if(!editing&&!insertReference?.shiftGeneratedAddresses&&occupiedAddresses&&point.inputs.some(input=>input.channelId===effectiveChannelId&&occupiedAddresses.has(input.ioa))){
      setFailure(true);setMessage('设备点号已被此通道上的其他点使用，请更换。');return;
    }
    const releaseOperation=context.localForward?beginLocalForwardOperation():()=>{};
    const afterPointId = drawer||editing ? page.afterPointId || '' : '';
    const nextPage=!appliedSearch&&!!insertReference?.shiftPreview&&
      insertReference.row===(page.pageNumber||1)*(page.pageSize||pageSize);
    const targetPage=(page.pageNumber||1)+(nextPage?1:0);
    const tablePosition=!nextPage&&drawer&&tableWrapRef.current?{top:tableWrapRef.current.scrollTop,left:tableWrapRef.current.scrollLeft}:null;
    const requestScope = scope;
    const serial = begin(); let committed = false;
    try {
      const stored = context.localForward&&insertReference&&!editing?await client.insert(effectiveRevisionId,page.revisionRowVersion,point,insertReference.id,controller.current.signal):await client.save(effectiveRevisionId, page.revisionRowVersion, point, editing, controller.current.signal,insertReference&&!editing?insertReference:undefined);
      if (serial !== sequence.current || requestScope !== activeScope.current) return;
      committed = true;
      if(embedded)focusAfterSave.current=requestScope;
      if(tablePosition)restoreScroll.current={...tablePosition,scope:requestScope,pageNumber:page.pageNumber||1};
      setEditor(null);setUnknownPoint(null);setReadback(null);setSelected(stored.id);setInsertReference(null);
      if(!drawer){if(!editing){setSearch('');setAppliedSearch('');}setPage(null);}
      if(!context.pointStage)context.onChanged(effectiveRevisionId);
      const query={afterPointId,pageNumber:drawer||editing?targetPage:1,channelId:effectiveChannelId,
        text:drawer||editing?appliedSearch:'',kind:pointKind};
      const signal=controller.current.signal;
      const maintenance=drawer&&!unified?await readMaintenancePage(effectiveRevisionId,query,signal):null;
      const result=maintenance?.result??await readPoints(effectiveRevisionId,query,signal);
      if (serial !== sequence.current || requestScope !== activeScope.current) return;
      if(maintenance)applyMaintenanceTypes(maintenance);
      const cursor=embedded?result.afterPointId:afterPointId;lastCursor.current=cursor;if(embedded)pageNumberRef.current=result.pageNumber;setPage({...result,afterPointId:cursor});setUnitSelection([]);
      setMessage(embedded ? `“${stored.name || stored.id}”已保存。` : `逻辑点 ${stored.id} 草稿已保存。移除输入不会删除逻辑点；请重新生成或上传工件并独立发布。`);
    } catch (reason) {
      if (serial === sequence.current && requestScope === activeScope.current) {
        restoreScroll.current=null;setPage(null);
        if(context.localForward&&reason.saved){setEditor(null);setFailure(true);setMessage(reason.code==='INSERT_READBACK_UNKNOWN'?'插入已保存，但未能核对顺延结果；请刷新并检查点表。':reason.unknown?'配置已保存，运行状态待核验。':`配置已保存、未运行：${reason.message}`);context.onChanged(effectiveRevisionId);return;}
        if (!committed && [0, 502, 503, 504].includes(reason.status)) {
          if(!editing){setUnknownPoint({pointId:point.id,scope:requestScope});setReadback(null);}
          context.onChanged(effectiveRevisionId);
        }
        if (committed && reason.status !== 401) {
          setFailure(true); setMessage(`逻辑点 ${point.id} 已保存；列表刷新失败，请重新读取。`);
        } else error(reason);
      }
    } finally {releaseOperation();if (serial === sequence.current && requestScope === activeScope.current) setBusy(false);}
  }
  async function checkUnknownPoint() {
    if(!unknownPoint||unknownPoint.scope!==scope||busy||!context.editable)return;
    const requestScope=scope,pointId=unknownPoint.pointId,serial=begin();
    try {
      const actual=await client.get(effectiveRevisionId,pointId,controller.current.signal);
      if(serial!==sequence.current||requestScope!==activeScope.current)return;
      setReadback(actual);setMessage(`已按原 ID ${pointId} 读回当前定义，请核对下方内容。读回不代表已发布，也不归因于某次未知请求。`);
    } catch(reason) {
      if(serial===sequence.current&&requestScope===activeScope.current){setReadback(null);if(reason.status===404){setFailure(true);setMessage(`原 ID ${pointId} 暂未查到，保存结果仍未确认；不会自动重发。`);}else error(reason);}
    } finally {if(serial===sequence.current&&requestScope===activeScope.current)setBusy(false);}
  }
  async function removePoint() {
    if(!deletion||deletion.unknown||!page||busy||!context.editable||page.revisionRowVersion!==deletion.revisionRowVersion)return;
    const releaseOperation=context.localForward?beginLocalForwardOperation():()=>{};
    const requestScope=scope, serial=begin(), target=deletion.point;let committed=false;
    try {
      await client.remove(effectiveRevisionId,deletion.revisionRowVersion,target,controller.current.signal);
      if(serial!==sequence.current||requestScope!==activeScope.current)return;
      committed=true;
      setDeletion(null);setPage(null);setSelected('');lastCursor.current='';if(!context.pointStage)context.onChanged(effectiveRevisionId);
      const query={pageNumber:page.pageNumber||1,channelId:effectiveChannelId,text:appliedSearch,kind:pointKind};
      const signal=controller.current.signal;
      const maintenance=drawer&&!unified?await readMaintenancePage(effectiveRevisionId,query,signal):null;
      const result=maintenance?.result??await readPoints(effectiveRevisionId,query,signal);
      if(serial!==sequence.current||requestScope!==activeScope.current)return;
      if(maintenance)applyMaintenanceTypes(maintenance);
      if(embedded)pageNumberRef.current=result.pageNumber;setPage({...result,afterPointId:embedded?result.afterPointId:''});setMessage(context.localForward&&!context.pointStage?`“${target.name||target.id}”已删除并生效。`:`“${target.name||target.id}”已从草稿删除，发布后生效。`);
    } catch(reason) {
      if(serial!==sequence.current||requestScope!==activeScope.current)return;
      if(context.localForward&&reason.saved){setDeletion(null);setPage(null);setFailure(true);setMessage(reason.unknown?'配置已保存，运行状态待核验。':`配置已保存、未运行：${reason.message}`);context.onChanged(effectiveRevisionId);}
      else if(committed){setFailure(true);setMessage(`“${target.name||target.id}”已从草稿删除，但列表刷新失败，请重新读取。`);}
      else if([0,502,503,504].includes(reason.status)){
        setDeletion(previous=>({...previous,unknown:true,checked:false}));setPage(null);context.onChanged(effectiveRevisionId);
        setFailure(true);setMessage('删除结果未知，请按原点位 ID 核对；不会自动重试。');
      } else {if(reason.status===409&&reason.code!=='DRAFT_POINT_REFERENCED')setPage(null);error(reason);}
    } finally {releaseOperation();if(serial===sequence.current&&requestScope===activeScope.current)setBusy(false);}
  }
  async function checkDeletion() {
    if(!deletion?.unknown||busy||!context.editable)return;
    const requestScope=scope,serial=begin(),id=deletion.point.id;
    try {
      const found=await client.get(effectiveRevisionId,id,controller.current.signal);
      if(serial!==sequence.current||requestScope!==activeScope.current)return;
      setDeletion(previous=>({...previous,checked:true}));setMessage(`当前草稿仍有点位“${found.name||id}”；请关闭后重新读取并核对。`);
    } catch(reason) {
      if(serial!==sequence.current||requestScope!==activeScope.current)return;
      if(reason.status===404){setDeletion(previous=>({...previous,checked:true}));setMessage('当前未读到原点位；请重新读取草稿核对，不能据此判断是哪次请求造成的。');}
      else error(reason);
    } finally {if(serial===sequence.current&&requestScope===activeScope.current)setBusy(false);}
  }
  useEffect(() => {
    if (!focusAfterSave.current || busy || editor) return;
    const savedScope = focusAfterSave.current;
    focusAfterSave.current = '';
    if (embedded && savedScope === scope) (drawer?searchInput:refreshButton).current?.focus({preventScroll: true});
  }, [busy, drawer, editor, scope, embedded]);
  const point = page?.points.find(item => item.id === selected);
  const latest = editor && page?.points.find(item => item.id === editor.id);
  const canEdit = context.editable && !!page && !busy;
  const selectedStatePoints=page?.points.filter(point=>unitSelection.includes(point.id))||[];
  const selectedStateType=selectedStatePoints.length&&selectedStatePoints.every(point=>point.type===selectedStatePoints[0].type)?selectedStatePoints[0].type:'';
  const changeScope = change => {cancel(); lastCursor.current = ''; setPage(null); change();};
  const inputsFor = value => effectiveChannelId ? value.inputs.filter(input => input.channelId === effectiveChannelId) : value.inputs;
  const visiblePoints = page?.points || [];
  function searchAllPoints() {
    if (!canRead || busy || editor || deletion || bulkOpen || bulkHistoryOpen || bulkStateOpen) return;
    const text = search.trim();
    if (text.length > 128 || /[\x00-\x1f]/.test(text)) {setFailure(true);setMessage('搜索内容不能超过 128 个字符或包含控制字符。');return;}
    lastCursor.current = '';pageNumberRef.current=1; setAppliedSearch(text); setPage(null); setUnitSelection([]); setSelected('');
    void load(false, true, false, effectiveRevisionId, effectiveChannelId, text);
  }
  const filtersLocked=!canRead||busy||!!editor||!!deletion||!!paste||bulkOpen||bulkHistoryOpen||bulkStateOpen||targetEditing;
  const pasteAvailable=!pasteUnknown&&drawer&&unified&&!!effectiveChannelId&&(!context.localForward||!!context.pointStage);
  const openPaste=reference=>{
    if(!pasteAvailable||!canEdit||filtersLocked)return;
    setPasteType(reference?.type||(pointKind==='measurement'?'analog':pointKind==='other'?'counter':'single_point'));
    setPaste({reference});
  };
  async function reviewPaste(text){
    const rows=readPointPaste(text),{reference}=paste;
    const expected=page.revisionRowVersion,requestScope=scope,run=begin();
    const signal=controller.current.signal;
    try{
      const check=()=>{if(signal.aborted||run!==sequence.current||requestScope!==activeScope.current)
        throw new DOMException('当前点表已变化。','AbortError');};
      const type=reference?.type||pasteType;
      const result=context.localForward?await client.nextAddresses(expected,signal):
        await client.nextAddresses(effectiveRevisionId,expected,effectiveChannelId,signal);
      check();
      if(!result)throw Error('没有读全当前通道的点表，请重新读取后再试。');
      const occupied=context.localForward?null:result.occupied;
      const anchor=reference?.inputs.find(input=>input.channelId===effectiveChannelId);
      if(reference&&(reference.inputs.length!==1||!anchor?.enabled||!Number.isInteger(anchor.ioa)))
        throw Error('请从已启用且只绑定当前通道的点之后插入。');
      let next=reference?anchor.ioa+1:suggestedPointAddress(context.localForward?result:result.suggestions,effectiveChannelId,type);
      const points=rows.map(row=>{
        while(!reference&&Number.isInteger(next)&&occupied?.has(next))next++;
        if(!Number.isInteger(next)||next<0||next>0xffffff)throw Error(`第 ${row.line} 行没有可用设备点号。`);
        const point=createPointEntry({reference,channelId:effectiveChannelId,channelOptions,automaticAddress:context.localForward,type});
        point.name=row.name;point.inputs[0].ioa=next++;
        return point;
      });
      const ref=reference?{id:reference.id,rowVersion:reference.rowVersion,shiftGeneratedAddresses:true}:undefined;
      const candidate=context.localForward?await client.planPaste(expected,points,ref,signal):undefined;
      check();
      return points.map(point=>({name:point.name,point,detail:`设备点号 ${point.inputs[0].ioa}`,expected,requestScope,ref,candidate}));
    }finally{if(run===sequence.current&&requestScope===activeScope.current)setBusy(false);}
  }
  async function applyPaste(rows){
    const first=rows[0];
    if(!first||!canEdit||first.expected!==page.revisionRowVersion||first.requestScope!==scope)throw Error('点表已变化，请重新预览。');
    const run=begin(),signal=controller.current.signal;let committed=false;
    try{
      await client.savePaste(effectiveRevisionId,first.expected,rows.map(row=>row.point),first.ref,signal,first.candidate);
      committed=true;
      if(run!==sequence.current||first.requestScope!==activeScope.current)return;
      if(!context.pointStage)context.onChanged(effectiveRevisionId);
      const result=await readPoints(effectiveRevisionId,{pageNumber:page.pageNumber||1,channelId:effectiveChannelId,text:appliedSearch,kind:pointKind},signal);
      if(run!==sequence.current||first.requestScope!==activeScope.current)return;
      pageNumberRef.current=result.pageNumber;lastCursor.current=result.afterPointId;
      setPage(result);setUnitSelection([]);setMessage(`已加入 ${rows.length} 个点，点击「保存并生效」后应用。`);
    }catch(error){
      if(error.status===401)context.onSessionExpired?.();
      if(error.unknown||committed){
        if(error.unknown)setPasteUnknown(rows.map(({point})=>({id:point.id,name:point.name})));
        setPaste(null);setFailure(true);setPage(null);
        setMessage(committed?'已加入配置，但列表刷新失败。请重新读取，不要重复添加。':error.message);
        if(!context.pointStage)context.onChanged(effectiveRevisionId);
      }
      throw error;
    }finally{if(run===sequence.current&&first.requestScope===activeScope.current)setBusy(false);}
  }
  function changePointKind(kind) {
    if(kind===pointKind||filtersLocked)return;
    setPointKind(kind);lastCursor.current='';pageNumberRef.current=1;setPage(null);setUnitSelection([]);setSelected('');
    if(unified&&['control','setpoint'].includes(kind))return;
    void load(false,true,false,effectiveRevisionId,effectiveChannelId,appliedSearch,{kind});
  }
  async function saveUnits() {
    if (!canEdit || editor || !unitSelection.length) return;
    const requestScope=scope,serial=begin();
    try {
      const result=await savePointUnits({client,revisionId:effectiveRevisionId,revisionRowVersion:page.revisionRowVersion,points:page.points.filter(p=>unitSelection.includes(p.id)),unit:bulkUnit.trim(),signal:controller.current.signal});
      if(serial!==sequence.current||requestScope!==activeScope.current)return;
      setMessage(`已手动设置 ${result.saved} 个点位的单位，发布后生效；数值未换算。`);setBulkOpen(false);setUnitSelection([]);setPage(null);context.onChanged(effectiveRevisionId);
    } catch(reason) {if(serial===sequence.current&&requestScope===activeScope.current){setFailure(true);setMessage(reason.message);setPage(null);if(reason.status===401)context.onSessionExpired?.();}}
    finally{if(serial===sequence.current&&requestScope===activeScope.current)setBusy(false);}
  }
  async function saveHistory() {
    if (!canEdit || editor || !unitSelection.length || !bulkHistoryOpen) return;
    const requestScope=scope,serial=begin();
    try {
      const result=await savePointHistory({client,revisionId:effectiveRevisionId,revisionRowVersion:page.revisionRowVersion,
        points:page.points.filter(p=>unitSelection.includes(p.id)),enabled:bulkHistoryEnabled,signal:controller.current.signal});
      if(serial!==sequence.current||requestScope!==activeScope.current)return;
      setMessage(`已设置 ${result.saved} 个点位的历史策略，${result.unchanged} 个点位保持原状；发布后按工程历史能力生效。`);
      setBulkHistoryOpen(false);setUnitSelection([]);setPage(null);context.onChanged(effectiveRevisionId);
    } catch(reason) {
      if(serial===sequence.current&&requestScope===activeScope.current){setFailure(true);setMessage(reason.message);setPage(null);
        context.onChanged(effectiveRevisionId);if(reason.status===401)context.onSessionExpired?.();}
    } finally {if(serial===sequence.current&&requestScope===activeScope.current)setBusy(false);}
  }
  async function saveSwitchConfiguration() {
    if(!canEdit || editor || !bulkStateOpen) return;
    const requestScope=scope,serial=begin();
    try {
      const result=await saveSwitchStates({client,revisionId:effectiveRevisionId,revisionRowVersion:page.revisionRowVersion,
        points:page.points.filter(point=>unitSelection.includes(point.id)),zeroIsOpen,openValue:bulkOpenValue.trim(),closedValue:bulkClosedValue.trim(),signal:controller.current.signal});
      if(serial!==sequence.current||requestScope!==activeScope.current)return;
      setMessage(`已设置 ${result.saved} 个点位的开关状态含义，发布后生效。`);setBulkStateOpen(false);setUnitSelection([]);setPage(null);context.onChanged(effectiveRevisionId);
    } catch(reason) {if(serial===sequence.current&&requestScope===activeScope.current){setFailure(true);setMessage(reason.message);setPage(null);context.onChanged(effectiveRevisionId);if(reason.status===401)context.onSessionExpired?.();}}
    finally {if(serial===sequence.current&&requestScope===activeScope.current)setBusy(false);}
  }
  async function addPoint(reference,referenceRow) {
    if (!canEdit || editor) return;
    let value,suggestions=null,occupied=null,requestScope,serial;
    try {
      value=drawer?createPointEntry({reference,channelId:effectiveChannelId,channelOptions,automaticAddress:context.localForward,type:pointKind==='measurement'?'analog':pointKind==='other'?'counter':undefined}):defaultPoint();
      if(drawer&&!(context.localForward&&reference)&&value.inputs[0].channelId){
        requestScope=scope;serial=begin();
        try {
          const direct=context.localForward;
          const result=direct?await client.nextAddresses(page.revisionRowVersion,controller.current.signal):
            await client.nextAddresses(effectiveRevisionId,page.revisionRowVersion,value.inputs[0].channelId,controller.current.signal);
          if(serial!==sequence.current||requestScope!==activeScope.current)return;
          suggestions=direct?result:result?.suggestions||null;
          occupied=direct?null:result?.occupied||null;
          if(!reference&&suggestions)
            value.inputs[0].ioa=suggestedPointAddress(suggestions,value.inputs[0].channelId,value.type);
        } finally {if(serial===sequence.current&&requestScope===activeScope.current)setBusy(false);}
      }
    } catch(reason){if(!serial||(serial===sequence.current&&requestScope===activeScope.current))error(reason);return;}
    if(!drawer&&effectiveChannelId)value.inputs[0].channelId=effectiveChannelId;
    let shiftPreview=null;
    if(reference&&!context.localForward){
      const anchor=reference.inputs.find(input=>input.channelId===value.inputs[0].channelId);
      const blocked=reason=>{setFailure(true);setMessage(reason);};
      if(reference.inputs.length!==1||!anchor?.enabled||!Number.isInteger(anchor.ioa)){
        blocked('此参考点不是已启用的单绑定采集点，无法顺延设备点号。');
        return;
      }
      if(!occupied?.has(anchor.ioa)){
        blocked('未能读全当前号段，请重新读取点表后再插入。');
        return;
      }
      const start=anchor.ioa+1;
      let firstFree=start;
      while(firstFree<=0xffffff&&firstFree-start<=10000&&occupied.has(firstFree))firstFree++;
      if(firstFree>0xffffff||firstFree-start>10000){
        blocked('连续号段没有可用的顺延空间，未改动任何点号。');
        return;
      }
      shiftPreview={start,firstFree};
      value.inputs[0].ioa=start;
    }
    if(reference)setSelected(reference.id);
    setInsertReference(reference?{id:reference.id,name:reference.name,rowVersion:reference.rowVersion,row:referenceRow,
      shiftPreview,shiftGeneratedAddresses:!!shiftPreview}:null);
    setAddressSuggestions(suggestions);setOccupiedAddresses(occupied);setFailure(false);setEditorAdvanced(false);setEditing(false);setVerificationOpen(false);setEditor(value);
  }
  function addUnboundPoint() {
    if(!canEdit||editor||effectiveChannelId)return;
    setEditing(false);setVerificationOpen(false);setUnknownPoint(null);setReadback(null);
    setEditor({...defaultPoint(),sourceKind:'unbound',inputs:[],historyPolicy:null});
  }
  function editPoint(value) {
    if (!canEdit || editor) return;
    setAddressSuggestions(null);setOccupiedAddresses(null);setSelected(value.id); setEditing(true); setEditorAdvanced(false); setVerificationOpen(false); setEditor(clone(value));
  }
  const closeEditor = () => {if (!busy){setEditor(null);setInsertReference(null);setUnknownPoint(null);setReadback(null);}};
  const tableSelectedId = visiblePoints.some(value => value.id === selected) ? selected : visiblePoints[0]?.id;
  const newerPointVersion = !!(editor && editing && latest && latest.rowVersion !== editor.rowVersion);
  useEffect(() => {
    if (embedded && editor && (failure || newerPointVersion)) setVerificationOpen(true);
  }, [embedded, !!editor, failure, newerPointVersion]);
  const compactEditor=!!(editor&&drawer&&!editorAdvanced&&editor.inputs.length===1);
  const editorCanSave=canEdit&&!unknownPoint&&(!editing||(latest?.rowVersion===editor?.rowVersion&&latest?.type===editor?.type));
  const editorForm = editor && (compactEditor
    ? <CompactPointEditor formId={formId} value={editor} localForward={context.localForward} automaticInsert={!!(context.localForward&&insertReference&&!editing)} addressSuggestions={addressSuggestions} occupiedAddresses={occupiedAddresses} referenceRow={insertReference?.row} shiftPreview={insertReference?.shiftPreview} onChange={setEditor} onSave={save} busy={busy} editing={editing} channelOptions={channelOptions} fixedChannelId={effectiveChannelId} referenceName={insertReference?.name} canSave={editorCanSave}/>
    : !editing&&editor.sourceKind==='unbound'
    ? <UnboundPointEditor value={editor} onChange={setEditor} onSave={save} onCancel={closeEditor} busy={busy} canSave={canEdit&&!unknownPoint}/>
    : <PointEditor centralHistory={context.business==='central'} value={editor} onChange={setEditor} onSave={save} onCancel={closeEditor} busy={busy} editing={editing} allowEmptyInputs={editing || editor.inputProtocol === 'iec61850'} typeOptions={editor.inputProtocol === 'iec61850' ? [{value:'single_point',label:'单点状态'},{value:'analog',label:'模拟量'}] : undefined} inputProtocolOptions={[{value:'iec104',label:'IEC104'},{value:'iec61850',label:'IEC61850 MMS（高级模型）'}]} canSave={canEdit&&!unknownPoint && (!editing || (latest?.rowVersion === editor.rowVersion && latest?.type === editor.type))} saveLabel={embedded ? '保存' : undefined} hint={embedded ? '保存的配置，发布后生效。' : undefined}/>);
  const unknownView=unknownPoint&&<section className="pc-point-hint" aria-label="点位保存结果核查"><p>原逻辑点 ID：{unknownPoint.pointId}。保存结果未知，已停止再次保存；请按原 ID 读取当前定义核对。</p><button className="pc-point-button" type="button" disabled={busy||!context.editable} onClick={checkUnknownPoint}>按原逻辑点 ID 核对</button>{readback&&<><PointDetail centralHistory={context.business==='central'} point={readback}/><button className="pc-point-button" type="button" disabled={busy} onClick={()=>{setEditor(clone(readback));setEditing(true);setUnknownPoint(null);setReadback(null);setPage(null);setMessage('已采用读回定义，请重新读取点表核验当前草稿与点位版本后编辑。');}}>采用读回定义，转入编辑</button></>}</section>;
  const rebase = editor && editing && latest && latest.rowVersion !== editor.rowVersion && <p className={embedded ? 'eg-inline-alert' : 'pc-point-hint'}>点位版本已变化，请核对最新输入与历史策略。<button className={embedded ? 'eg-button' : 'pc-point-button'} id="draft-point-rebase" type="button" disabled={busy || latest.type !== editor.type} onClick={()=>{setSelected(editor.id);setEditor({...editor,rowVersion:latest.rowVersion});}}>以新版本继续编辑</button></p>;
  const displayedKinds=unified?selectableKinds:availableKinds;
  const typePanel=drawer&&displayedKinds.some(([kind])=>kind===pointKind)
    ?{role:'tabpanel',id:`${typeTabsId}-panel`,'aria-labelledby':`${typeTabsId}-${pointKind}`,tabIndex:0}:undefined;
  if(embedded&&controlKind&&engineeringControl)return <EngineeringAcquisitionControlPoints
    key={JSON.stringify([context.projectId,effectiveRevisionId,effectiveChannelId,pointKind,context.actorUserId])}
    context={{...context,revisionId:effectiveRevisionId}} channelId={effectiveChannelId} kind={pointKind}
    onPendingChange={setTargetEditing} typePanel={typePanel}
    tabs={<PointTypeTabs types={displayedKinds} value={pointKind} id={typeTabsId}
      label="采集点类型" disabled={filtersLocked} onChange={changePointKind}/>}/>;
  if(embedded&&controlKind)return <div className="eg-device-points eg-config-data">
    <section className="eg-list-pane ps-point-list" aria-label="采集点列表">
      <div className="eg-pane-heading"><PointTypeTabs types={displayedKinds} value={pointKind} id={typeTabsId}
        label="采集点类型" disabled={filtersLocked} onChange={changePointKind}/></div>
      <div {...typePanel} className="lac-pane"><LocalAcquisitionControlPoints context={context} channelId={effectiveChannelId}
        kind={pointKind} onPendingChange={setTargetEditing}/></div>
    </section>
  </div>;
  if (embedded) return <div className="eg-device-points eg-config-data">
    <section className={`eg-list-pane${drawer?' ps-point-list':''}`} aria-label={drawer?'采集点列表':undefined}>
      <input id="draft-point-version" type="hidden" readOnly value={page?.revisionRowVersion || ''}/>
      <div className="eg-pane-heading">
        {!drawer&&<div><h2>{effectiveChannelId ? '采集点表' : '工程总点表'} <button className="eg-icon-button" id="draft-point-check" ref={refreshButton} type="button" title="重新读取本页点表" aria-label="重新读取点表" disabled={!canRead || busy || bulkHistoryOpen || bulkStateOpen} onClick={()=>load()}><Icon name="refresh" size={16}/></button></h2><p>{effectiveChannelId || '全部设备'} · {page ? `本页 ${page.points.length} 个逻辑点` : busy ? '正在读取' : '待读取'}</p></div>}
        {drawer&&<PointTypeTabs types={displayedKinds} value={pointKind} id={typeTabsId}
          label="采集点类型" disabled={filtersLocked} onChange={changePointKind}/>}
        <PointMaintenanceToolbar inputRef={searchInput} search={search} onSearchChange={setSearch} onSearch={searchAllPoints}
          searchLabel={drawer?'按名称或点位 ID 搜索':'搜索完整点表'} locked={filtersLocked}>
          {!published&&!context.localReadOnly && <button className="eg-button primary" id="draft-point-new" type="button" disabled={!canEdit || !!editor || bulkOpen || bulkHistoryOpen || bulkStateOpen} onClick={()=>addPoint()}><Icon name="plus"/>添加点</button>}
          {pasteAvailable&&!hideRowActions&&<button type="button" className="eg-button" disabled={!canEdit||filtersLocked} onClick={()=>openPaste()}>批量添加</button>}
          {!drawer&&!effectiveChannelId&&<button className="eg-button" id="draft-point-new-unbound" type="button" disabled={!canEdit||!!editor||bulkHistoryOpen||bulkStateOpen} onClick={addUnboundPoint}>新建未绑定点</button>}
        </PointMaintenanceToolbar>
      </div>
      {!drawer&&<div className="eg-toolbar"><button type="button" className="eg-button" disabled={!canEdit||!!editor||bulkHistoryOpen||bulkStateOpen||!unitSelection.length} onClick={()=>setBulkOpen(true)}>批量设置单位（{unitSelection.length}）</button>{['central','auxiliary'].includes(context.business)&&<button type="button" className="eg-button" disabled={!canEdit||!!editor||bulkOpen||bulkStateOpen||!unitSelection.length} onClick={()=>setBulkHistoryOpen(true)}>批量设置历史（{unitSelection.length}）</button>}{context.business==='central'&&<button type="button" className="eg-button" disabled={!canEdit||!!editor||bulkOpen||bulkHistoryOpen||bulkStateOpen||!unitSelection.length} onClick={()=>{setZeroIsOpen(null);setBulkOpenValue('');setBulkClosedValue('');setBulkStateOpen(true);}}>批量设置开关状态（{unitSelection.length}）</button>}<span>仅修改本页勾选点位；保存草稿后需发布。{context.business==='central'&&appliedSearch&&` 当前搜索：${appliedSearch}`}</span></div>}
      {bulkOpen&&<section className="pc-point-hint" aria-label="批量设置单位"><label>单位（留空表示清除）<input aria-label="批量单位" value={bulkUnit} maxLength={32} disabled={busy} onChange={e=>setBulkUnit(e.target.value)}/></label><p>将为勾选的 {unitSelection.length} 个点位设置人工单位。逐点保存，遇到冲突或未知结果立即停止。</p><button type="button" disabled={!canEdit||!unitSelection.length} onClick={()=>void saveUnits()}>保存选中点位单位</button><button type="button" disabled={busy} onClick={()=>setBulkOpen(false)}>取消</button></section>}
      {bulkStateOpen&&<section className="pc-point-hint" aria-label="批量设置开关状态">
        {!['single_point','double_point','enumeration'].includes(selectedStateType)?<p role="alert">请选择相同类型的单点、双点或枚举点。</p>:selectedStateType==='enumeration'?<div className="pc-point-fields"><label>分位源值<input aria-label="批量分位源值" value={bulkOpenValue} maxLength={64} disabled={busy} onChange={e=>setBulkOpenValue(e.target.value)}/></label><label>合位源值<input aria-label="批量合位源值" value={bulkClosedValue} maxLength={64} disabled={busy} onChange={e=>setBulkClosedValue(e.target.value)}/></label></div>:<label>{selectedStateType==='single_point'?'单点':'双点'}状态含义<select aria-label={selectedStateType==='single_point'?'单点状态含义':'双点状态含义'} value={zeroIsOpen===null?'':zeroIsOpen?'zero-open':'zero-closed'} disabled={busy} onChange={e=>setZeroIsOpen(e.target.value===''?null:e.target.value==='zero-open')}><option value="">请选择</option><option value="zero-open">{selectedStateType==='single_point'?'0 为分，1 为合':'off 为分，on 为合'}</option><option value="zero-closed">{selectedStateType==='single_point'?'0 为合，1 为分':'off 为合，on 为分'}</option></select></label>}
        <p>仅处理本页勾选的同类型点。请按现场点表确认选中点具有相同含义；保存后覆盖这些点已有状态配置。逐点保存，遇到冲突或未知结果立即停止。</p>
        <button type="button" disabled={!canEdit||!selectedStatePoints.length||!['single_point','double_point','enumeration'].includes(selectedStateType)||(selectedStateType==='enumeration'?(!bulkOpenValue.trim()||!bulkClosedValue.trim()||bulkOpenValue.trim()===bulkClosedValue.trim()):zeroIsOpen===null)} onClick={()=>void saveSwitchConfiguration()}>保存选中点位状态</button><button type="button" disabled={busy} onClick={()=>setBulkStateOpen(false)}>取消</button></section>}
      {bulkHistoryOpen&&<section className="pc-point-hint" aria-label="批量设置历史"><label>历史记录<select aria-label="批量历史记录状态" value={bulkHistoryEnabled?'enabled':'disabled'} disabled={busy} onChange={e=>setBulkHistoryEnabled(e.target.value==='enabled')}><option value="enabled">启用</option><option value="disabled">关闭</option></select></label><p>仅处理当前页勾选的 {unitSelection.length} 个点，其他点保持原状；已有点的历史策略会保留。启用时保留已有策略；新启用的状态量按值和质量变化记录，遥测及累计量按质量变化及 60 秒新观测记录。关闭不删除已有历史。</p><p>最多选择 10000 个留史点；可使用“留史点选择”跨页选点或添加画面上的点。请以已发布配置和历史查询为准。</p><p>逐点保存，遇到冲突或结果未知立即停止；请重新读取核对。</p><button type="button" disabled={!canEdit||!unitSelection.length} onClick={()=>void saveHistory()}>保存选中点位历史</button><button type="button" disabled={busy} onClick={()=>setBulkHistoryOpen(false)}>取消</button></section>}
      {visiblePoints.length ? <div ref={tableWrapRef} {...typePanel} className={`eg-table-wrap${drawer?' ps-point-table-wrap':''}`}><table className={`eg-data-table${drawer?' ps-point-table':''}`} style={drawer?pointTableWidth((hideRowActions?378:532)+sequenceColumn.width,pointNameWidth):undefined}>
        {drawer&&<colgroup>{sequenceColumn.col}<col className="ps-col-name" style={{width:pointNameWidth??undefined}}/><col className="ps-col-type"/><col className="ps-col-address"/><col className="ps-col-value"/><col className="ps-col-unit"/>{!hideRowActions&&<col className="ps-col-actions"/>}</colgroup>}
        <thead><tr>{drawer&&sequenceColumn.heading}{!drawer&&<th scope="col"><input type="checkbox" aria-label="选择本页筛选点位" checked={visiblePoints.length>0&&visiblePoints.every(p=>unitSelection.includes(p.id))} disabled={!canEdit||!!editor||bulkOpen||bulkHistoryOpen||bulkStateOpen} onChange={e=>setUnitSelection(e.target.checked?visiblePoints.map(p=>p.id):[])}/></th>}<th scope="col" className={drawer?'ps-point-name-heading':undefined}>点名称{drawer&&<PointNameResizeHandle width={pointNameWidth} onResize={setPointNameWidth} onReset={()=>setPointNameWidth(null)}/>}</th><th scope="col">类型</th><th scope="col">采集地址</th>{drawer&&<th scope="col" title="每 10 秒刷新">已发布值</th>}<th scope="col" title={drawer?'草稿配置单位，发布后生效':undefined}>单位</th>{['central','auxiliary'].includes(context.business)&&!drawer&&<th scope="col">草稿历史策略</th>}{!drawer&&<th scope="col">输入配置</th>}{!hideRowActions&&<th scope="col">操作</th>}</tr></thead>
        <tbody>{visiblePoints.map((value,index) => {
          const inputs = inputsFor(value);
          const enabledInputs = inputs.filter(input => input.enabled).length;
          const addresses = inputs.map(input => `${input.channelId} / IOA ${input.ioa} / TI ${input.typeId} / ${input.enabled ? '配置启用' : '配置停用'}`).join('\n');
          const channelName = input => channelOptions.find(channel=>channel.id===input.channelId)?.name || input.channelId;
          const reading=publishedReadings[value.id];
          const defaultEdit = value.id === tableSelectedId;
          return <tr key={value.id} className={selected === value.id ? 'selected' : ''}>
            {drawer&&<td className="ps-point-row-index" title={context.localForward&&value.sourceSheet?`${value.sourceOrder??'—'} · ${value.sourceSheet}`:undefined}>{context.localForward?(value.sourceOrder??'—'):((page?.pageNumber||1)-1)*(page?.pageSize||pageSize)+index+1}{context.localForward&&value.sourceSheet&&<small>{value.sourceSheet}</small>}</td>}{!drawer&&<td><input type="checkbox" aria-label={`选择点位 ${value.name}`} checked={unitSelection.includes(value.id)} disabled={!canEdit||!!editor||bulkOpen||bulkHistoryOpen||bulkStateOpen} onChange={e=>setUnitSelection(ids=>e.target.checked?[...ids,value.id]:ids.filter(id=>id!==value.id))}/></td>}<td>{hideRowActions?<span className="ps-point-text" title={value.name||value.id}>{value.name||value.id}</span>:<button className={drawer?'ps-point-name':'eg-row-link'} type="button" disabled={!canEdit || !!editor || bulkOpen || bulkHistoryOpen || bulkStateOpen} onClick={()=>editPoint(value)} title={`${value.name || value.id}（逻辑点 ID：${value.id}）`}>{value.name || value.id}</button>}</td>
            <td>{maintenancePointTypeLabel(value.type)}</td><td className={drawer?'ps-point-address':'eg-mono'} title={addresses} tabIndex={drawer?0:undefined}>{inputs.length === 1 ? drawer?<span className="ps-point-address-text">{!effectiveChannelId&&<span className="ps-point-channel-name">{channelName(inputs[0])}</span>}<span className="ps-point-ioa">{inputs[0].ioa}</span><small>TI {inputs[0].typeId}</small></span>:<>{effectiveChannelId ? inputs[0].ioa : `${inputs[0].channelId} / ${inputs[0].ioa}`}<small>TI {inputs[0].typeId}</small></> : inputs.length ? <>{inputs.length} 项输入<small>{inputs.slice(0, 2).map(input => effectiveChannelId ? input.ioa : `${input.channelId} / ${input.ioa}`).join('、')}{inputs.length > 2 ? '…' : ''}</small></> : '无 IEC104 输入'}</td>
            {drawer&&<td title={reading?[reading.value,reading.unit,reading.status,reading.received].filter(Boolean).join(' · '):undefined}>
              {reading?.displayValue??reading?.value??'—'}{reading?.status&&reading.status!=='当前有效'&&<small>{reading.status}</small>}
            </td>}<td title={value.unit||reading?.unit}>{displayPointUnit(value.unit||reading?.unit)||'—'}</td>{['central','auxiliary'].includes(context.business)&&!drawer&&<td>{value.historyPolicy?'已配置':'未配置'}</td>}{!drawer&&<td>{inputs.length ? <Badge tone={enabledInputs ? 'blue' : 'neutral'}>{inputs.length === 1 ? enabledInputs ? '配置启用' : '配置停用' : `${enabledInputs}/${inputs.length} 项启用`}</Badge> : '—'}</td>}
            {!hideRowActions&&<td><div className={drawer?'ps-point-row-actions':undefined}><button className={drawer?'ps-point-action':'eg-button'} id={defaultEdit ? 'draft-point-edit' : undefined} type="button" aria-label={`编辑${value.name || value.id}`} disabled={!canEdit || !!editor || !!deletion || bulkOpen || bulkHistoryOpen || bulkStateOpen} onClick={()=>editPoint(value)}>{!drawer&&<Icon name="gear" size={16}/>}编辑</button>{drawer&&<button className="ps-point-action" type="button" aria-label={`参考${value.name||value.id}插入点`} disabled={!canEdit||!!editor||!!deletion||!canInsertPoint(value,effectiveChannelId)} title={context.localForward?undefined:'在此行后插入'} onClick={()=>addPoint(value,((page?.pageNumber||1)-1)*(page?.pageSize||pageSize)+index+1)}>插入</button>}{pasteAvailable&&canInsertPoint(value,effectiveChannelId)&&<button type="button" className="ps-point-action"
              disabled={!canEdit||filtersLocked} onClick={()=>openPaste(value)}>批量插入</button>}{drawer&&<button className="ps-point-action" type="button" aria-label={`删除${value.name||value.id}`} disabled={!canEdit||!!editor||!!deletion} onClick={()=>{setFailure(false);setMessage('');setDeletion({point:clone(value),revisionRowVersion:page.revisionRowVersion});}}>删除</button>}</div></td>}
          </tr>;
        })}</tbody>
      </table></div> : <div className="eg-empty" {...typePanel}>
        <strong>{busy||published&&!page&&!failure&&effectiveChannelId?'正在读取点表':!page?'点表尚未读取':appliedSearch?'未找到匹配点':'暂无点位'}</strong>
        {drawer&&!page&&failure&&!busy?<button className="eg-button" type="button" disabled={filtersLocked}
          onClick={()=>void load(false,false,false,effectiveRevisionId,effectiveChannelId,appliedSearch,{refreshKinds:true})}>重新读取</button>
          :<p>{!page?(published?(busy||!failure&&effectiveChannelId?'':'请重新读取点表。'):'读取当前草稿后维护点表。'):appliedSearch?'调整搜索条件后重试。':published?'当前范围没有已发布的点位。':'可以添加点或导入点表。'}</p>}
      </div>}
      <TablePagination pageNumber={page?.pageNumber||1} pageSize={page?.pageSize||pageSize} loading={busy} totalCount={page?.totalCount??null} totalPages={page?.totalPages||1} disabled={!page||!canRead||busy||!!editor||!!deletion||bulkOpen||bulkHistoryOpen||bulkStateOpen} onPage={target=>void load(false,false,false,effectiveRevisionId,effectiveChannelId,appliedSearch,{pageNumber:target,navigation:true})} onPageSize={size=>{setPageSize(size);void load(false,true,false,effectiveRevisionId,effectiveChannelId,appliedSearch,{pageNumber:1,size,navigation:true});}}/>
      <div className="eg-pane-footnote">
        {pasteUnknown&&<details><summary>核对上一次批量操作</summary>
          <p>服务器未确认写入结果。请重新读取点表并核对以下点位，不要重复粘贴。</p>
          <ul>{pasteUnknown.map(({id,name})=><li key={id}>{name} · <code>{id}</code></li>)}</ul>
          <button type="button" className="eg-button" onClick={()=>setPasteUnknown(null)}>已核对，继续编辑</button>
        </details>}
        {!context.localForward&&!drawer&&<span>{published?'已发布点表 · 只读':'保存的配置，发布后生效。'}</span>}
        <p id="draft-point-message" hidden={!failure && !busy && (!page || !message || message === '本页点表已刷新。' || message.startsWith('已读取'))} className={failure ? 'eg-inline-alert' : 'eg-note'} role={failure ? 'alert' : 'status'} aria-live="polite">{failure ? message : busy ? '正在读取或保存…' : page ? message : ''}</p>
        {!drawer&&<details><summary>输入绑定与高级协议说明</summary><p>按通道筛选包含禁用的 IEC104 输入引用；{effectiveChannelId ? '表格地址与启用摘要只显示当前通道。' : '工程总点表显示各点的全部 IEC104 输入。'}编辑保留逻辑点的全部输入和完整历史策略。MMS 绑定见高级运行模型。移除输入保留逻辑点与历史策略，保存不代表节点实际生效。</p></details>}
      </div>
    </section>
    {paste&&<PointPasteDialog title={paste.reference?'批量插入点':'批量添加点'} busy={busy} onClose={()=>setPaste(null)}
      prompt={paste.reference?`粘贴点名称列，或一行一个名称。新点按顺序插到「${paste.reference.name}」之后，后续设备点号按规则顺延，生效前请核对设备点表。`:undefined}
      options={!paste.reference&&pointKind==='signal'?(locked,reset)=><label>点类型<select value={pasteType} disabled={locked}
        onChange={e=>{setPasteType(e.target.value);reset();}}><option value="single_point">单点遥信</option><option value="double_point">双点遥信</option></select></label>:undefined}
      review={reviewPaste} onApply={applyPaste}/>}
    {deletion&&<Dialog title={`删除点 · ${deletion.point.name||deletion.point.id}`} busy={busy} onClose={()=>{if(!busy){setDeletion(null);if(!page)void load(false,true);}}}>
      <p>{context.localForward&&!context.pointStage?'删除并生效后，点位将从配置中移除。已有转发引用需要先处理。':'删除只修改草稿，发布后生效。已有引用需要先处理。'}</p>
      {message&&<p className={failure?'eg-inline-alert':'eg-note'} role={failure?'alert':'status'}>{message}</p>}
      <div className="eg-toolbar">{deletion.unknown?<button type="button" className="eg-button" disabled={busy} onClick={checkDeletion}>按原点位 ID 核对</button>:<button type="button" className="eg-button primary" disabled={busy||!page||page.revisionRowVersion!==deletion.revisionRowVersion} onClick={removePoint}>确认删除</button>}<button type="button" className="eg-button" disabled={busy} onClick={()=>{setDeletion(null);if(!page)void load(false,true);}}>关闭</button></div>
    </Dialog>}
    {editor && <PointEditorContainer title={editing ? `编辑点 · ${editor.name || editor.id}` : editor.sourceKind==='unbound'?'新建未绑定逻辑点':insertReference?'插入点':'添加点'} onClose={closeEditor} busy={busy} drawer={drawer}
      footer={drawer&&<>
        {compactEditor&&!context.localForward&&!insertReference?.shiftGeneratedAddresses&&<button type="button" className="eg-button ps-point-more" disabled={busy} onClick={()=>setEditorAdvanced(true)}>更多设置</button>}
        <button type="button" className="eg-button" disabled={busy} onClick={closeEditor}>取消</button>
        <button type="submit" className="eg-button primary" form={compactEditor?formId:'draft-point-form'} disabled={!editorCanSave}>
          {compactEditor&&context.localForward&&!context.pointStage?'保存并生效':'保存'}
        </button>
      </>}>
      <div className="eg-point-edit-dialog eg-point-editor-embedded">
        {failure && <p className="eg-inline-alert" role="alert">{message}</p>}
        {unknownView}
        {editorForm}
        {(!drawer||editorAdvanced||failure||newerPointVersion)&&<details className="eg-advanced eg-point-verification" open={verificationOpen} onToggle={event=>setVerificationOpen(event.currentTarget.open)}>
          <summary><Icon name="gear"/>高级版本核验<Icon name="down"/></summary>
          <div className="eg-advanced-body">
            <div className="eg-toolbar"><button className="eg-button" id="draft-point-dialog-check" type="button" disabled={!context.editable || busy} onClick={()=>load()}>读取最新点表</button><span className="eg-note">读取后核对最新定义，再继续保存。</span></div>
            {editing && latest && <details className="eg-advanced" open={newerPointVersion}><summary>查看最新点定义、全部输入与历史策略</summary><PointDetail centralHistory={context.business==='central'} point={latest}/></details>}
            {rebase}
          </div>
        </details>}
      </div>
    </PointEditorContainer>}
  </div>;
  return <div className="pc-point-management">
    <p className="pc-point-hint">工程已发布版本：{context.activeRevisionId || '尚未发布'} · 当前查看：草稿</p>
    <p className="pc-point-hint">本页输入列和通道筛选仅表示 IEC104 输入；MMS 绑定见高级运行模型。逻辑点 ID 与协议地址分别保存；移除 IEC104 输入后，逻辑点及历史策略保留。</p>
    <div className="pc-point-controls">
    <div className="pc-point-fields">
      <label htmlFor="draft-point-revision"><span>草稿修订 ID</span><input id="draft-point-revision" value={revisionId} disabled={!context.editable || busy} maxLength={64} onChange={event=>changeScope(()=>{setRevisionId(event.target.value);setEditor(null);setSelected('');})}/></label>
      <label htmlFor="draft-point-version"><span>草稿版本</span><input id="draft-point-version" readOnly value={page?.revisionRowVersion || ''}/></label>
      {fixedChannelId === undefined && <label htmlFor="draft-point-channel-filter"><span>按 IEC104 引用通道筛选（可空）</span><input id="draft-point-channel-filter" value={channelId} disabled={!context.editable || busy} maxLength={64} onChange={event=>changeScope(()=>setChannelId(event.target.value))}/></label>}
    </div>
    <div className="pc-point-actions"><button className="pc-point-button" id="draft-point-check" disabled={!context.editable || busy} onClick={()=>load()}>读取点表</button><button className="pc-point-button pc-point-primary" id="draft-point-new" disabled={!canEdit || !!editor || bulkOpen} onClick={()=>addPoint()}>新增逻辑点</button>{!effectiveChannelId&&<button className="pc-point-button" id="draft-point-new-unbound" disabled={!canEdit||!!editor} onClick={addUnboundPoint}>新建未绑定点</button>}</div>
    </div>
    <p id="draft-point-message" className={failure?'pc-point-error':'pc-point-hint'} role={failure?'alert':'status'} aria-live="polite">{message}</p>
    {page && <><PointList centralHistory={context.business==='central'} bindingsLabel="IEC104 输入" emptyBindingsText="无 IEC104 输入" points={page.points} selectedId={selected} onSelect={id=>{if(!busy)setSelected(id);}} emptyText={effectiveChannelId?'该通道没有 IEC104 逻辑点引用（含禁用绑定）；MMS 绑定见运行模型。':'当前草稿没有逻辑点，可新增 IEC104 或 IEC61850 输入点。'}/>{page.afterPointId && <button className="pc-point-button" disabled={busy || !!editor} onClick={()=>load(false,true)}>返回第一页</button>}{page.nextAfterPointId && <button className="pc-point-button" disabled={busy || !!editor} onClick={()=>load(true)}>{context.business==='central'?'下一页':'下一页点位'}</button>}</>}
    {point && <PointDetail centralHistory={context.business==='central'} point={point} bindingsLabel="IEC104 输入"><button className="pc-point-button" id="draft-point-edit" disabled={!canEdit || !!editor || bulkOpen} onClick={()=>{setEditing(true);setEditor(clone(point));}}>编辑点位草稿</button></PointDetail>}
    {rebase}
    {unknownView}
    {editorForm}
    <CalculationEditor context={{...context, revisionId:effectiveRevisionId}}/>
  </div>;
}
