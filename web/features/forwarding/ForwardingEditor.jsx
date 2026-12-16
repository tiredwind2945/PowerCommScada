import {CancelMaintenanceDialog} from '../points/CancelMaintenanceDialog.jsx';
import {Iec104Ranges} from './Iec104Ranges.jsx';
import {withIec104Ranges} from './iec104-ranges.mjs';
import {runtimeFocus} from './runtime-focus.mjs';
import {addSelectedPoints, applyIec104ChannelBatch, insertIec104ForwardPoint, verifyInsertedForwardMappings, describeIoaConflicts, readAllSelectedSources} from './select-points.mjs';
import React, {useEffect, useMemo, useRef, useState} from 'react';
import {createForwardingClient} from './client.mjs';
import {createLocalForwardingClient} from './local-forward-client.mjs';
import {choosePointTableFile,readLocalPointTable,readDraftForwardingPointTable,writePointTable} from '../project/local-point-table-export.mjs';
import {createSetupClient} from '../project/setup-client.mjs';
import {beginLocalForwardOperation} from '../project/local-forward-operation.mjs';
import {importForwardingCsv} from './csv-import.mjs';
import {protocolLabels, pointLabels, sendModeLabels, createDestination, createMapping, sourceEligibility, validateConfiguration, configurationRuntimeIssues, iec104TypesForSource, mappingCanRun, sourceCanRun, newStableId} from './model.mjs';
import {readPendingForwardingOperation, persistPendingForwardingOperation, clearPendingForwardingOperation} from './pending.mjs';
import {ForwardingUnknownSave} from './ForwardingUI.jsx';
import './forwarding.css';

import {ForwardingWorkflow} from '../common/ForwardingWorkflow.jsx';
import {RcdImport} from './RcdImport.jsx';
import {SimpleForwarding} from './SimpleForwarding.jsx';
import {ForwardPointSelection} from './ForwardPointSelection.jsx';
import {PublishedForwardPointSelection} from './PublishedForwardPointSelection.jsx';
import {forwardCounterTab} from './forward-point-tabs.mjs';
import {fourRemotePointTabs} from '../../shared/ui/PointTypeTabs.jsx';
import {previewIec104Numbering} from './renumber.mjs';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {HelpTooltip} from '../../shared/ui/Tooltip.jsx';
export function ForwardingEditor({context}) {
  const sharedForwarding = ['forward', 'auxiliary', 'central'].includes(context.business);
  const [detailed, setDetailed] = useState(false), [pointKind,setPointKind]=useState('signal');
  const withoutControlDestination=(configuration,id)=>{
    if(!configuration.controlMappings)return configuration;
    const next={...configuration},rows=next.controlMappings.filter(row=>row.destinationId!==id);
    if(rows.length)next.controlMappings=rows;else delete next.controlMappings;
    return next;
  };
  const simpleMode = sharedForwarding && !detailed;
  const [page, setPage] = useState(null), [configuration, setConfiguration] = useState(null), [baseline, setBaseline] = useState('');
  const [selectedId, setSelectedId] = useState(''), [step, setStep] = useState(0), [newProtocol, setNewProtocol] = useState('iec104Server'), [selectionView, setSelectionView] = useState(false);
  const [pendingSelectId,setPendingSelectId]=useState(''),[newSelectionId,setNewSelectionId]=useState('');
  const sourceAttempt = useRef(''), newDestinationIds = useRef(new Set());
  const [points, setPoints] = useState([]), [knownPoints, setKnownPoints] = useState([]), [sourceNodes, setSourceNodes] = useState([]), [pointCursor, setPointCursor] = useState('');
  const [sourceVersion, setSourceVersion] = useState(''), [pointSearch, setPointSearch] = useState(''), [sourceQuery, setSourceQuery] = useState({nodeId: '', q: ''}), [sourceTrail, setSourceTrail] = useState([]), [sourceAfter, setSourceAfter] = useState(''), [mappingPage, setMappingPage] = useState(0), [mappingSearch,setMappingSearch]=useState('');
  const [pointTypeFilter,setPointTypeFilter]=useState(''), [sourceChannelFilter,setSourceChannelFilter]=useState('');
  const [controlSaveSlot,setControlSaveSlot]=useState(null);
  const [editorPending,setEditorPending]=useState(false),[editorReset,setEditorReset]=useState(0);
  const [leaveAction, setLeaveAction] = useState(null),[cancelChanges,setCancelChanges]=useState(false);
  const keepKindOnCancel=useRef(false);
  const leaveState = useRef(null), leaveAfterResolution = useRef(null);
  const latestFailure = useRef(null);
  const [busy, setBusy] = useState(false), [conflict, setConflict] = useState(false), [unknown, setUnknown] = useState(() => context.localForward?null:readPendingForwardingOperation(context)), [rcdPending,setRcdPending] = useState(false), [accessBlocked,setAccessBlocked] = useState(false);
  const [published, setPublished] = useState(null);
  const callbacks = useRef(context), serial = useRef(0), controller = useRef(null), suspended = useRef(null), publishAfterSave = useRef(''); callbacks.current = context;
  const client = useMemo(() => context.localForward?createLocalForwardingClient(context):createForwardingClient(context), [context.projectId, context.revisionId, context.csrfToken,context.localForward]);
  const dirty = !!configuration && JSON.stringify(configuration) !== baseline;
  const editable = context.editable && !context.browseForwarding && !busy && !conflict && !unknown && !accessBlocked;
  const selected = configuration?.destinations.find(item => item.destinationId === selectedId);
  const mappings = configuration?.mappings.filter(item => item.destinationId === selectedId) || [];
  const nodes = sourceNodes.map(item => item.nodeId);
  const sourceReady = !!page && sourceVersion === page.revisionRowVersion;
  const errors = configuration ? [...validateConfiguration(configuration), ...configurationRuntimeIssues(configuration)] : [];
  leaveState.current = {canPrompt:(dirty || editorPending) && !!configuration && !busy && !unknown && !rcdPending && !accessBlocked};
  latestFailure.current = failure;

  useEffect(()=>{if(!keepKindOnCancel.current)setPointKind('signal');keepKindOnCancel.current=false;setEditorPending(false);setEditorReset(value=>value+1);setPendingSelectId('');setNewSelectionId('');},[context.actorUserId,context.epoch,context.projectId,context.revisionId]);
  useEffect(()=>{if(pendingSelectId&&configuration?.destinations.some(item=>item.destinationId===pendingSelectId)){setPendingSelectId('');void selectPoints(pendingSelectId);}},[pendingSelectId,configuration]);

  useEffect(() => {
    if (!sharedForwarding) return;
    const request = proceed => {
      if (!leaveState.current.canPrompt) return false;
      setLeaveAction(current => current || {proceed});
      return true;
    };
    request.canPrompt = () => leaveState.current.canPrompt;
    context.registerLeaveHandler?.(request);
    return () => {context.registerLeaveHandler?.(null); leaveAfterResolution.current=null;};
  }, [context.business, context.actorUserId, context.epoch, context.projectId, context.revisionId]);

  useEffect(() => { callbacks.current.onPendingChange?.(dirty || editorPending || !!unknown || rcdPending || accessBlocked); }, [dirty, editorPending, unknown, rcdPending, accessBlocked]);
  useEffect(() => {
    const action = leaveAfterResolution.current;
    if (!action || dirty || busy || unknown || rcdPending || accessBlocked || !configuration) return;
    leaveAfterResolution.current = null;
    callbacks.current.onPendingChange?.(false);
    action();
  }, [leaveAction, dirty, busy, unknown, rcdPending, accessBlocked, configuration]);
  useEffect(() => {
    if (!publishAfterSave.current || dirty || unknown || busy || conflict || rcdPending || accessBlocked) return;
    const revisionId = publishAfterSave.current;
    publishAfterSave.current = '';
    callbacks.current.onPendingChange?.(false);
    callbacks.current.onPublish?.(revisionId);
  }, [dirty, unknown, busy, conflict, rcdPending, accessBlocked]);
  useEffect(() => () => { serial.current++; controller.current?.abort(); suspended.current=null; callbacks.current.onPendingChange?.(false); }, []);
  useEffect(()=>{const saved=suspended.current;if(saved&&(saved.actorUserId!==context.actorUserId||saved.epoch!==context.epoch||saved.projectId!==context.projectId||saved.revisionId!==context.revisionId)){suspended.current=null;setAccessBlocked(false);}},[context.actorUserId,context.epoch,context.projectId,context.revisionId]);
  useEffect(() => {
    if (!context.visible) { serial.current++; controller.current?.abort(); setBusy(false); return; }
    if (context.projectId && (context.revisionId||context.browseForwarding) && !dirty && !unknown) void load();
  }, [client, context.visible, context.refreshVersion]);
  useEffect(() => {
    if (!dirty && !editorPending && !unknown && !rcdPending && !accessBlocked) return;
    const warn = event => { event.preventDefault(); event.returnValue = ''; };
    window.addEventListener('beforeunload', warn); return () => window.removeEventListener('beforeunload', warn);
  }, [dirty, editorPending, unknown, rcdPending, accessBlocked]);

  useEffect(() => {
    if (context.browseForwarding || !sharedForwarding || !context.visible || !page || busy || sourceReady || conflict || unknown || rcdPending || accessBlocked) return;
    const key = `${page.revisionId}:${page.revisionRowVersion}`;
    if (sourceAttempt.current === key) return;
    sourceAttempt.current = key;
    void loadSources(false, {nodeId: '', q: ''});
  }, [context.business, context.visible, page, busy, sourceReady, conflict, unknown, rcdPending, accessBlocked]);

  function begin() { controller.current?.abort(); controller.current = new AbortController(); setBusy(true); return ++serial.current; }
  function reportError(message) {
    if (message && callbacks.current.visible) callbacks.current.onError?.(message);
  }
  function failure(error, pendingConfiguration=configuration) {
    if ([401,403].includes(error.status)){setEditorPending(false);setEditorReset(value=>value+1);}
    if (error.status === 401) {callbacks.current.onSessionExpired?.();return;}
    if (error.status === 403) {
      if(pendingConfiguration && JSON.stringify(pendingConfiguration)!==baseline && page){suspended.current={configuration:structuredClone(pendingConfiguration),actorUserId:context.actorUserId,epoch:context.epoch,projectId:context.projectId,revisionId:context.revisionId,revisionRowVersion:page.revisionRowVersion,configurationRowVersion:page.configurationRowVersion};setAccessBlocked(true);}
      setConfiguration(null); setPage(null); setSelectedId(''); setPoints([]); setKnownPoints([]); setSourceNodes([]); setPublished(null);
    }
    if (error.status === 409) setConflict(true);
    reportError(error.status===403 && suspended.current ? '当前权限不足，未保存配置已从页面隐藏并暂留在当前页面内存中。当前无法核验编辑授权，不能恢复或保存；刷新、退出或切换会清除该副本。' : error.message || '读取转发配置失败，请重试。');
  }
  function install(body) {
    sourceAttempt.current = '';
    newDestinationIds.current.clear();
    setPage(body); setConfiguration(body.configuration); setBaseline(JSON.stringify(body.configuration)); setConflict(false);
    const focus=context.runtimeReference?.destinationId?runtimeFocus(context.runtimeReference,{projectId:context.projectId,activeRevisionId:context.activeRevisionId,destinations:body.configuration.destinations}):null;
    setSelectedId(current=>focus?focus.status==='found'?focus.item.destinationId:'':body.configuration.destinations.some(item=>item.destinationId===current)?current:body.configuration.destinations[0]?.destinationId||'');
    setPoints([]); setKnownPoints([]); setSourceNodes([]); setPointCursor(''); setSourceVersion(''); setSourceTrail([]); setSourceAfter(''); setSourceQuery({nodeId: '', q: ''}); setMappingPage(0);
    setEditorReset(value=>value+1);setEditorPending(false);
  }
  async function load() {
    if(editorPending){reportError('请先确定或取消当前编辑。');return;}
    if(accessBlocked){reportError('当前无法核验编辑授权，暂存内容不能恢复；可明确放弃后重新读取。');return;}
    if(rcdPending){reportError('请先加入或放弃尚未完成的 RCD 选择。');return;}
    const n = begin();
    try {
      const body=context.browseForwarding&&!context.localForward
        ? context.activeRevisionId ? await client.published(controller.current.signal) : null
        : await client.draft(controller.current.signal);
      if(n!==serial.current)return;
      if(context.browseForwarding&&!context.localForward&&body&&body.revisionId!==context.activeRevisionId)throw Error('已发布版本已变化，请刷新工程。');
      if(body)install(body);
      else {
        const empty={schemaVersion:2,projectId:context.projectId,destinations:[],mappings:[],iec104Ranges:[]};
        setPage(null);setConfiguration(empty);setBaseline(JSON.stringify(empty));
      }
    }
    catch (error) { if (n === serial.current) failure(error); }
    finally { if (n === serial.current) setBusy(false); }
  }
  async function exportTarget(target) {
    if(dirty||busy||!page||editorPending||unknown||conflict||accessBlocked||rcdPending)return;
    const n=begin(),epoch=context.epoch,projectId=context.projectId,revisionId=context.revisionId;
    const isCurrent=()=>n===serial.current&&callbacks.current.visible&&callbacks.current.epoch===epoch&&callbacks.current.projectId===projectId&&callbacks.current.revisionId===revisionId;
    try{const handle=await choosePointTableFile('forwarding',target.name);if(!isCurrent())return;const table=context.localForward?await readLocalPointTable({kind:'forwarding',id:target.destinationId,generation:page.revisionRowVersion,csrfToken:context.csrfToken,isCurrent,signal:controller.current.signal}):await readDraftForwardingPointTable({targetId:target.destinationId,revisionId,revisionRowVersion:page.revisionRowVersion,configurationRowVersion:page.configurationRowVersion,contentSha256:page.contentSha256,forwardingClient:client,setupClient:createSetupClient({projectId,csrfToken:context.csrfToken,isCurrent}),isCurrent,signal:controller.current.signal});await writePointTable(handle,table,isCurrent);}
    catch(error){if(isCurrent()&&error.name!=='AbortError')failure(error);}
    finally{if(n===serial.current)setBusy(false);}
  }
  function update(transform) { if (editable) setConfiguration(previous => transform(structuredClone(previous))); }
  function patchDestination(values) { update(next => ({...next, destinations: next.destinations.map(item => item.destinationId === selectedId ? {...item, ...values} : item)})); }
  function patchSettings(values) { patchDestination({[selected.protocol]: {...selected[selected.protocol], ...values}}); }
  function patchPolicy(values) { patchDestination({sendPolicy: {...selected.sendPolicy, ...values}}); }
  function patchMapping(id, values) { update(next => ({...next, mappings: next.mappings.map(item => item.mappingId === id ? {...item, ...values} : item)})); }
  function patchAddress(mapping, key, values) { patchMapping(mapping.mappingId, {[key]: {...mapping[key], ...values}}); }
  function addDestination() {
    if (!editable || !configuration || rcdPending) return;
    const destination = createDestination(newProtocol, simpleMode ? (nodes.length === 1 ? nodes[0] : '') : (nodes[0] || ''));
    if(newProtocol==='iec104Server') destination.iec104Server.allowedClientAddresses=[''];
    if (simpleMode && destination.nodeId) destination.enabled = true;
    if (simpleMode && newProtocol==='udpSender') {
      Object.assign(destination.udpSender,{remotePort:9300,localAddress:'0.0.0.0',payloadProfileId:'ev8000.point.v1',stationId:0,timestampZone:'Asia/Shanghai',missingSourceTime:'sendTime',ackMode:'none'});
      destination.qualityLossPolicy='allowWithDiagnostic';
      destination.sendPolicy.mode='everyUpdate';
    }
    if (simpleMode && !destination.nodeId) newDestinationIds.current.add(destination.destinationId);
    update(next => ({...next, destinations: [...next.destinations, destination]})); setSelectedId(destination.destinationId); setStep(0); setMappingPage(0);
  }
  function addPoint(point) {
    if (!selected || !sourceReady || !sourceEligibility(point, selected.nodeId).eligible || !selected.nodeId) return;
    if (mappings.some(item => item.sourcePointId === point.id)) { reportError('这个源点已映射到当前目标。'); return; }
    if (simpleMode) {
      try { const next = addSelectedPoints(configuration, selectedId, [point]); setConfiguration(next); setMappingPage(Math.floor(mappings.length / 32)); }
      catch (error) { reportError(error.message); }
      return;
    }
    const mapping = createMapping(selected, point, mappings.length);
    update(next => ({...next, mappings: [...next.mappings, mapping]})); setMappingPage(Math.floor(mappings.length / 32));
    if (!mapping.enabled) reportError('候选映射未启用，当前来源与输出类型不相容。');
  }
  function addPagePoints(candidates = points) {
    if (!editable || !sourceReady || !selected?.nodeId || rcdPending) return;
    const eligible = candidates.filter(point => point.sourceKind !== 'calculated' && sourceEligibility(point, selected.nodeId).eligible);
    try {
      const next = addSelectedPoints(configuration, selectedId, eligible);
      setConfiguration(next);
    } catch (error) { reportError(error.message); }
  }
  function removePagePoints(candidates = points) {
    if (!editable || !sourceReady || rcdPending) return;
    const ids = new Set(candidates.map(point => point.id));
    update(next => ({...next, mappings:next.mappings.filter(mapping => mapping.destinationId !== selectedId || !ids.has(mapping.sourcePointId))}));
  }
  async function addAllCurrentPoints() {
    if (!editable || !page || !selected?.nodeId || rcdPending) return;
    const n = begin();
    try {
      const all = await readAllSelectedSources(client, {revisionRowVersion:page.revisionRowVersion, nodeId:selected.nodeId, signal:controller.current.signal});
      if (n !== serial.current) return;
      const eligible=all.filter(point=>point.sourceKind!=='calculated'&&sourceEligibility(point,selected.nodeId).eligible&&sourceCanRun(point,selected));
      const next = addSelectedPoints(configuration, selectedId, eligible);
      setConfiguration(next);
      setKnownPoints(previous => [...new Map([...previous, ...all].map(point => [point.id, point])).values()]);
      if (all.length > eligible.length) reportError(`${all.length-eligible.length} 个点的来源或协议类型不符合条件，未加入。`);
    } catch (error) { if (n === serial.current) failure(error); }
    finally { if (n === serial.current) setBusy(false); }
  }
  async function applyChannelBatch(options) {
    if (!editable || !page || !selected?.nodeId || rcdPending) return '当前不能编辑，请刷新后重试。';
    if (options.revisionRowVersion !== page.revisionRowVersion || options.baseline !== JSON.stringify({destination:selected,mappings,ranges:configuration.iec104Ranges})) return '转发配置已变化，请重新生成编号预览。';
    try {
      const result = applyIec104ChannelBatch(configuration, selectedId, options);
      if (!result.plan.rows.length) return '没有可新增的采集点。';
      setConfiguration(result.configuration);
      setKnownPoints(previous => [...new Map([...previous, ...options.points].map(point => [point.id, point])).values()]);
      return '';
    } catch (error) { return error.message || '无法应用选点，请重新预览。'; }
  }
  async function insertForwardPoint(reference,point) {
    if(!editable||!page||!selected?.nodeId||rcdPending)return '当前不能插入，请刷新后重试。';
    if(reference.baseline!==JSON.stringify({destination:selected,mappings,ranges:configuration.iec104Ranges}))return '转发配置已变化，请关闭后重新选择。';
    try {
      const result=insertIec104ForwardPoint(configuration,selectedId,reference.mapping.mappingId,point);
      const issues=[...validateConfiguration(result.configuration),...configurationRuntimeIssues(result.configuration),...describeIoaConflicts(result.configuration,pointNames)];
      if(issues.length)return issues[0];
      setConfiguration(result.configuration);
      setKnownPoints(previous=>[...new Map([...previous,point].map(item=>[item.id,item])).values()]);
      return '';
    } catch(error){return error.message||'插入失败，请重新读取后重试。';}
  }
  function planPastedForwardPoints(points,reference){
    if(!editable||!page||!selected?.nodeId||rcdPending)throw Error('当前不能编辑，请重新读取。');
    const before=JSON.stringify({destination:selected,mappings,ranges:configuration.iec104Ranges});
    if(reference&&reference.baseline!==before)throw Error('转发配置已变化，请关闭后重新选择。');
    const used=new Set(mappings.map(mapping=>mapping.sourcePointId));
    for(const point of points){
      if(used.has(point.id))throw Error(`「${point.name}」已加入当前转发目标。`);
      used.add(point.id);
    }
    let next=configuration;
    if(reference){
      let previous=reference.mapping.mappingId;
      for(const point of points){
        const result=insertIec104ForwardPoint(next,selectedId,previous,point);
        next=result.configuration;previous=result.inserted.mappingId;
      }
    }else{
      next=addSelectedPoints(next,selectedId,points);
    }
    const issues=[...validateConfiguration(next),...configurationRuntimeIssues(next),...describeIoaConflicts(next,pointNames)];
    if(issues.length)throw Error(issues[0]);
    const addedIds=new Set(points.map(p=>p.id));
    const previewByPoint=new Map(next.mappings.filter(m=>m.destinationId===selectedId&&addedIds.has(m.sourcePointId)).map(m=>[m.sourcePointId,m]));
    const addresses=new Map(next.mappings.map(m=>[m.mappingId,m.iec104Address?.ioa]));
    const shifted=mappings.filter(m=>m.iec104Address&&m.iec104Address.ioa!==addresses.get(m.mappingId)).length;
    return {before:JSON.stringify([page.revisionRowVersion,before]),next,shifted,details:points.map(point=>{
      const row=previewByPoint.get(point.id);
      return row?.iec104Address?`输出点号 ${row.iec104Address.ioa}`:row?.udpAddress?.monitorIndex!==undefined?`监控索引 ${row.udpAddress.monitorIndex}`:'';
    })};
  }
  function applyPastedForwardPoints(points,reference,expected){
    if(expected!==JSON.stringify([page?.revisionRowVersion,JSON.stringify({destination:selected,mappings,ranges:configuration.iec104Ranges})]))throw Error('转发配置已变化，请重新预览。');
    const result=planPastedForwardPoints(points,reference);
    setConfiguration(result.next);
    setKnownPoints(previous=>[...new Map([...previous,...points].map(item=>[item.id,item])).values()]);
  }
  async function importCsv(file) {
    if (!file || !editable || !selected || !sourceReady || rcdPending) return;
    const n = begin();
    try {
      if (file.size === 0 || file.size > 1024 * 1024 || !/\.csv$/i.test(file.name)) throw Error('请选择不超过 1 MiB 的 UTF-8 CSV 点表。');
      const text = new TextDecoder('utf-8', {fatal:true}).decode(await file.arrayBuffer());
      if (n !== serial.current) return;
      const result = importForwardingCsv({configuration, destinationId:selectedId, points, text, sourceVersion, revisionVersion:page.revisionRowVersion});
      setConfiguration(result.configuration);
      setKnownPoints(previous => [...new Map([...previous,...points].map(point=>[point.id,point])).values()]);
      setMappingPage(0);
    } catch (error) { if (n === serial.current) reportError(error.message || '点表无效，未导入任何映射。'); }
    finally { if (n === serial.current) setBusy(false); }
  }
  async function loadSources(more = false, query = {nodeId: selected?.nodeId || '', q: pointSearch.trim()}, jumpPage = 0) {
    if (busy || !page || unknown || conflict || rcdPending) return;
    const direction = more === true ? 'next' : more === 'previous' ? 'previous' : 'first';
    const search = direction === 'first' ? query : sourceQuery;
    const afterPointId = direction === 'next' ? pointCursor : direction === 'previous' ? sourceTrail.at(-1) || '' : '';

    const n = begin();
    try {
      const body = await client.sources({...search, afterPointId, ...(sharedForwarding ? {limit:64} : {})}, controller.current.signal);
      if (n !== serial.current) return;
      if (body.revisionRowVersion !== page.revisionRowVersion || direction !== 'first' && sourceVersion !== page.revisionRowVersion) {
        setPoints([]); setKnownPoints([]); setSourceNodes([]); setSourceVersion(''); setConflict(true); reportError('采集草稿已变化。本地转发输入已保留，请读取最新完整配置后重新编辑。'); return;
      }
      setPoints(body.points); setPointCursor(body.nextAfterPointId); setSourceChannelFilter('');
      const referenced = new Set(configuration.mappings.map(mapping => mapping.sourcePointId));
      setKnownPoints(previous => [...new Map([...previous.filter(point => referenced.has(point.id)), ...body.points].map(point => [point.id, point])).values()]);
      setSourceTrail(previous => direction === 'first' ? [] : direction === 'next' ? [...previous, sourceAfter] : previous.slice(0, -1)); setSourceAfter(afterPointId);
      setSourceNodes(body.nodes); setSourceQuery(search); setSourceVersion(page.revisionRowVersion);
    } catch (error) { if (n === serial.current) failure(error); }
    finally { if (n === serial.current) setBusy(false); }
  }
  async function finish(receipt, n) {
    clearPendingForwardingOperation(context, receipt.operationId); setUnknown(null);
    callbacks.current.onChanged?.(receipt.revisionId);
    callbacks.current.onSaved?.(receipt);
    try { const body = await client.draft(controller.current.signal); if (n !== serial.current) return false; install(body); return true; }
    catch (error) { if (n === serial.current) { setConflict(true); reportError('保存凭证已确认；重新读取配置失败，请读取最新配置后继续编辑。'); if (error.status === 401) callbacks.current.onSessionExpired?.(); } return false; }
  }
  async function saveLocal(value,{verifyTargetId}={}) {
    const releaseOperation=beginLocalForwardOperation();
    const n=begin();
    let saved=false;
    try{const receipt=await client.save(structuredClone(value),page.configurationRowVersion,page.revisionRowVersion,'',controller.current.signal);if(n!==serial.current)return false;
      saved=true;
      let body=await client.draft(controller.current.signal);if(n!==serial.current)return false;
      if(selectionView&&Object.values(body.mappingCounts||{}).some(count=>count>0))body=await client.fullDraft(controller.current.signal);
      if(n!==serial.current)return false;if(verifyTargetId&&!verifyInsertedForwardMappings(value,body.configuration,verifyTargetId))throw Error('插入后转发点回读不一致。');install(body);reportError(['running','starting'].includes(receipt.runtimeState)?'':receipt.runtimeState==='degraded'?'配置已保存并生效，部分通道异常，请检查运行状态。':['stopped','error'].includes(receipt.runtimeState)?'配置已保存，未运行，请检查运行状态。':'配置已保存，运行状态待核验。');callbacks.current.onChanged?.(context.revisionId);return true;
    }catch(error){if(n===serial.current){if(saved){setConflict(true);reportError('配置已保存，但重新读取失败；请刷新配置后核验。');if(error.status===401)callbacks.current.onSessionExpired?.();else if(error.status===403)failure(error,value);}else{if(error.unknown)setUnknown({local:true});if(error.saved){try{const body=await client.draft(controller.current.signal);if(n===serial.current)install(body);}catch{}reportError(error.unknown?'配置已保存，运行状态待核验。':`配置已保存、未运行：${error.message}`);}else if(error.name!=='AbortError')failure(error,value);}}return false;
    }finally{releaseOperation();if(n===serial.current)setBusy(false);}
  }
  async function save(publish = false) {
    if (!editable || !page || rcdPending || editorPending) return false;
    if (publish && context.publicationDenied) {reportError('当前账号没有发布权限。');return false;}
    if (errors.length || conflictDetails.length) {
      setStep(3);
      reportError([...new Set([...errors,...conflictDetails])].join('\n'));
      return false;
    }
    if (!dirty) { if (publish) callbacks.current.onPublish?.(context.revisionId); return true; }
    if(context.localForward)return publish?saveLocal(configuration):false;
    const value = structuredClone(configuration), operationId = newStableId('operation');
    if (!persistPendingForwardingOperation(context, operationId)) { setUnknown(readPendingForwardingOperation(context)); reportError('无法保存待查证操作引用，请检查浏览器会话存储后重试。'); return false; }
    const n = begin(); setUnknown({projectId: context.projectId, revisionId: context.revisionId, actorUserId: context.actorUserId, operationId});
    try { const receipt = await client.save(value, page.configurationRowVersion, page.revisionRowVersion, operationId, controller.current.signal); const saved = n === serial.current && await finish(receipt, n); if (saved && publish) publishAfterSave.current=receipt.revisionId; return saved; }
    catch (error) {
      const uncertain = error.status === 0 || error.status === 502 || error.status >= 500;
      if (!uncertain) { clearPendingForwardingOperation(context, operationId); setUnknown(null); if (n === serial.current || [401, 403, 409].includes(error.status)) failure(error); }
      else if (n === serial.current) reportError(`保存结果未知。请查询原操作 ${operationId}，核验前不能再次保存。`);
      return false;
    } finally { if (n === serial.current) setBusy(false); }
  }
  function discardAndLeave() {
    if (!leaveAction || !leaveState.current.canPrompt) return;
    leaveAfterResolution.current = leaveAction.proceed;
    setEditorPending(false);setEditorReset(value=>value+1);
    setConfiguration(JSON.parse(baseline));
    setLeaveAction(null);
  }
  const cancelBlocked=busy||!!unknown||rcdPending||accessBlocked;
  const canCancelChanges=!!configuration&&!!(context.onCancelMaintenance||dirty||editorPending);
  function confirmCancel(){
    if(cancelBlocked||!canCancelChanges)return;
    if(context.onCancelMaintenance){
      keepKindOnCancel.current=true;
      if(!context.onCancelMaintenance()){keepKindOnCancel.current=false;return;}
    }
    if(baseline)setConfiguration(JSON.parse(baseline));
    setEditorPending(false);setEditorReset(value=>value+1);
    setPendingSelectId('');setNewSelectionId('');setCancelChanges(false);reportError('');
  }
  async function saveAndLeave() {
    const action = leaveAction;
    if (!action || !leaveState.current.canPrompt) return;
    if(!context.localForward&&await save()) leaveAfterResolution.current = action.proceed;
    setLeaveAction(null);
  }
  function copyOperationId() {
    const operationId = unknown?.operationId;
    if (!operationId) return;
    const clipboard = globalThis.navigator?.clipboard;
    if (!clipboard?.writeText) {reportError(`无法自动复制。原操作 ID 为 ${operationId}。`);return;}
    void clipboard.writeText(operationId).catch(()=>reportError(`无法自动复制。原操作 ID 为 ${operationId}。`));
  }
  useEffect(() => {
    if (unknown?.operationId) reportError(`保存结果待核验。请查询原操作 ${unknown.operationId}。`);
  }, []);
  async function verify() {
    if (busy || !unknown) return;
    const n = begin();
    if(context.localForward){try{const body=await client.draft(controller.current.signal);if(n===serial.current){install(body);setUnknown(null);}}catch(error){if(n===serial.current)failure(error);}finally{if(n===serial.current)setBusy(false);}return;}
    try { const receipt = await client.operation(unknown.operationId, controller.current.signal); if (n === serial.current) await finish(receipt, n); }
    catch (error) { if (n === serial.current) { if (error.status === 404) reportError('尚未找到原转发操作凭证，结果仍未确认。请稍后查询同一操作。'); else failure(error); } }
    finally { if (n === serial.current) setBusy(false); }
  }
  async function readPublished() {
    if (busy || unknown) return;
    const n = begin();
    try { const body = await client.published(controller.current.signal); if (n === serial.current) { setPublished(body);  } }
    catch (error) { if (n === serial.current) { if (error.status === 404) { setPublished(null); reportError('本工程尚无已发布版本；当前保存仍为草稿。'); } else failure(error); } }
    finally { if (n === serial.current) setBusy(false); }
  }
  const field = (label, key, options = {}) => <label key={key}>{label}<input aria-label={label} type={options.number ? 'number' : 'text'} value={selected[selected.protocol][key]} min={options.min} max={options.max} step="1" maxLength={options.number ? undefined : 255} disabled={!editable} onChange={event => patchSettings({[key]: options.number ? Number(event.target.value) : event.target.value})}/></label>;
  const pageChannels = [...new Set(points.flatMap(point=>(point.inputs||[]).filter(input=>input.enabled).map(input=>input.channelId)))];
  const filteredPoints = points.filter(point=>(!pointTypeFilter||point.type===pointTypeFilter)&&(!sourceChannelFilter||point.inputs?.some(input=>input.enabled&&input.channelId===sourceChannelFilter)));
  const pointNames = new Map(knownPoints.map(point=>[point.id, point.name]));
  const conflictDetails = sharedForwarding && configuration ? describeIoaConflicts(configuration,pointNames) : [];
  const filteredMappings = mappings.filter(mapping=>{
    const search=mappingSearch.trim().toLocaleLowerCase();
    return !search || [mapping.sourcePointId, pointNames.get(mapping.sourcePointId), mapping.iec104Address?.ioa, mapping.udpAddress?.monitorIndex, mapping.udpAddress?.key].some(value=>String(value??'').toLocaleLowerCase().includes(search));
  });
  const runtimeTarget=context.runtimeReference?.destinationId?runtimeFocus(context.runtimeReference,{projectId:context.projectId,activeRevisionId:context.activeRevisionId,destinations:configuration?.destinations||[]}):null;
  const runtimeTargetError = configuration && runtimeTarget?.status !== 'found' ? runtimeTarget?.message : '';
  useEffect(() => {reportError(runtimeTargetError);}, [runtimeTargetError]);
  const leaveDialog = leaveAction && <Dialog title="有未保存的修改" busy={busy} onClose={() => setLeaveAction(null)} footer={<><button type="button" className="eg-button" disabled={busy || !!unknown || rcdPending || accessBlocked} onClick={discardAndLeave}>不保存，离开</button>{!context.localForward&&<button type="button" className="eg-button eg-button-primary" disabled={!editable || !!errors.length || rcdPending || accessBlocked || editorPending} onClick={() => void saveAndLeave()}>保存并离开</button>}</>}><p>{editorPending?'请先确定或取消当前编辑，再保存。也可以放弃本地修改并离开。':context.localForward?'可以返回编辑，点击「保存并生效」，或放弃未保存的修改。':'离开前是否保存当前转发配置？'}</p>{errors.length > 0 && <p>请先修正页面上的配置错误，再保存。</p>}</Dialog>;

  async function selectPoints(id=selectedId,kind) {
    if([...fourRemotePointTabs,forwardCounterTab].some(([key])=>key===kind))setPointKind(kind);
    if(context.localForward&&page?.partial&&Object.values(page.mappingCounts||{}).some(count=>count>0)){
      const n=begin();
      try {
        const full=await client.fullDraft(controller.current.signal);if(n!==serial.current)return;
        if(full.revisionRowVersion!==page.revisionRowVersion||full.contentSha256!==page.contentSha256){setConflict(true);reportError('配置已变化，请刷新后重新编辑。');return;}
        const ids=new Set(configuration.destinations.map(item=>item.destinationId));
        const updated={...configuration,mappings:full.configuration.mappings.filter(item=>ids.has(item.destinationId))};
        const original=JSON.parse(baseline);setBaseline(JSON.stringify({...original,mappings:full.configuration.mappings}));
        setPage(full);setConfiguration(updated);setSelectedId(id);setSelectionView(true);
      } catch(error){if(n===serial.current)failure(error);} finally{if(n===serial.current)setBusy(false);}
      return;
    }
    setSelectedId(id);setSelectionView(true);
  }
  function batchMappings(ids,action){
    if(!editable||rcdPending)return;const chosen=new Set(ids);
    if(action==='enable'&&mappings.some(mapping=>chosen.has(mapping.mappingId)&&!mappingCanRun(mapping,selected))){reportError('所选点包含当前协议不能完整发送的类型，未批量启用。请核对输出类型。');return;}
    update(next=>({...next,mappings:action==='remove'?next.mappings.filter(item=>!chosen.has(item.mappingId)):next.mappings.map(item=>chosen.has(item.mappingId)?{...item,enabled:action==='enable'}:item)}));
  }
  function renumberMappings(ids,start){
    if(!editable||rcdPending)return '当前不能编辑。';
    try {
      const preview=previewIec104Numbering(configuration.mappings,selectedId,ids,start,configuration.iec104Ranges);
      const addresses=new Map(preview.map(item=>[item.mappingId,item.ioa]));
      update(next=>({...next,mappings:next.mappings.map(item=>addresses.has(item.mappingId)?{...item,iec104Address:{...item.iec104Address,ioa:addresses.get(item.mappingId)}}:item)}));
      return '';
    } catch(error) {return error.message;}
  }
  function applyMapping(candidate){
    if(!editable||rcdPending)return '当前不能编辑。';
    const issues=validateConfiguration({schemaVersion:2,projectId:configuration.projectId,destinations:[selected],mappings:[candidate],iec104Ranges:[]});
    if(candidate.enabled&&!mappingCanRun(candidate,selected))issues.push('当前 IEC 104 执行器不能完整发送此类型，请调整输出类型或停用此映射。');
    const source=knownPoints.find(point=>point.id===candidate.sourcePointId);
    if(candidate.enabled&&source&&candidate.iec104Address&&!iec104TypesForSource(source).includes(candidate.iec104Address.typeId))
      issues.push('采集点与输出类型不相容：不能补造 CP56 源时标，也不能把宽整数缩窄。');
    const others=mappings.filter(item=>item.mappingId!==candidate.mappingId);
    if(candidate.iec104Address&&others.some(item=>item.iec104Address?.ioa===candidate.iec104Address.ioa))issues.push('输出 IOA 与当前目标的其他点重复，请更换地址。');
    if(candidate.udpAddress&&others.some(item=>item.udpAddress?.key===candidate.udpAddress.key||candidate.udpAddress.monitorIndex!==undefined&&item.udpAddress?.monitorIndex===candidate.udpAddress.monitorIndex))issues.push('UDP 输出键或监控索引与其他点重复，请更换。');
    if(issues.length)return issues[0];
    patchMapping(candidate.mappingId,candidate);return '';
  }
  const useControlSave=context.localForward&&context.business==='forward'&&!context.browseForwarding&&
    selectionView&&!dirty&&['control','setpoint'].includes(pointKind)&&selected?.protocol==='iec104Server'&&
    !!selected.iec104Server?.commonAddress;
  if(sharedForwarding&&!detailed)return <>{leaveDialog}{cancelChanges&&<CancelMaintenanceDialog busy={cancelBlocked}
    onClose={()=>setCancelChanges(false)} onConfirm={confirmCancel} exitsEdit={!!context.onCancelMaintenance} keepsDraft={!context.localForward}/>}<SimpleForwarding
    context={context} page={page} configuration={configuration} selectedId={selectedId} baseline={baseline} pointKind={pointKind}
    nodes={nodes} sourceReady={sourceReady||context.browseForwarding} editable={context.browseForwarding?context.editable&&!busy:editable} busy={busy} conflict={conflict} unknown={unknown} rcdPending={rcdPending} accessBlocked={accessBlocked}
    controlSaveRef={useControlSave?setControlSaveSlot:undefined} dirty={dirty} runtimeTarget={runtimeTarget} selectionView={selectionView}
    onEditorPending={setEditorPending} editorPending={editorPending} editorReset={editorReset}
    onView={(value,kind)=>{setNewSelectionId('');value?void selectPoints(selectedId,kind):setSelectionView(false);}} onSelect={id=>{setNewSelectionId('');setSelectedId(id);}} onAdvanced={context.localForward?undefined:()=>{setNewSelectionId('');setSelectionView(false);setDetailed(true);}}
    onCommitTarget={(candidate,creating)=>{update(next=>({...next,destinations:creating?[...next.destinations,candidate]:next.destinations.map(item=>item.destinationId===candidate.destinationId?candidate:item)}));setSelectedId(candidate.destinationId);if(creating){setNewSelectionId(candidate.destinationId);setPendingSelectId(candidate.destinationId);}}}
    onRemove={id=>{update(next=>withIec104Ranges(withoutControlDestination({...next,destinations:next.destinations.filter(item=>item.destinationId!==id),mappings:next.mappings.filter(item=>item.destinationId!==id)},id),(next.iec104Ranges||[]).filter(item=>item.destinationId!==id)));if(selectedId===id)setSelectedId(configuration.destinations.find(item=>item.destinationId!==id)?.destinationId||'');}}
    onCancel={canCancelChanges?()=>setCancelChanges(true):undefined} cancelDisabled={cancelBlocked} onLoad={()=>void load()} onSources={()=>void loadSources(false,{nodeId:'',q:''})} onApply={()=>void save(true)} applyDisabled={context.browseForwarding||!editable||!page||context.localForward&&!dirty||rcdPending||accessBlocked||editorPending} onSelectPoints={(id,kind)=>{setNewSelectionId('');void selectPoints(id,kind);}} onExport={target=>void exportTarget(target)}
    onVerify={()=>void verify()} onCopy={copyOperationId}
    onDiscardBlocked={()=>{suspended.current=null;setAccessBlocked(false);setEditorPending(false);setEditorReset(value=>value+1);}}
  >{selected&&configuration&&context.browseForwarding&&!context.localForward&&page?<PublishedForwardPointSelection
    key={JSON.stringify([context.projectId,page.revisionId,selectedId])} selected={selected} configuration={configuration}
    revisionId={page.revisionId} onSessionExpired={context.onSessionExpired} kind={pointKind} onKindChange={setPointKind}/>:
    selected&&configuration&&(!context.browseForwarding||context.localForward)?<ForwardPointSelection key={selectedId} initialTab={selectedId===newSelectionId?'sources':'selected'} selected={selected} mappings={mappings} client={client} page={page} visible={context.visible&&selectionView} editable={editable} readOnly={context.browseForwarding} busy={busy} rcdPending={rcdPending}
    onEditorPending={setEditorPending} localForward={context.localForward} editorReset={editorReset} onSourceError={failure} onFinishSelection={()=>setNewSelectionId('')}
    controlContext={context.localForward&&context.business==='forward'||!context.localForward&&['auxiliary','central'].includes(context.business)?context:null}
    pointNames={pointNames} controlMappings={configuration.controlMappings} controlPoints={configuration.controlPoints} onControlMappings={rows=>update(next=>{
      const value={...next};if(rows.length)value.controlMappings=rows;else delete value.controlMappings;return value;
    })} forwardKind={pointKind} onForwardKindChange={setPointKind}
    controlSaveSlot={useControlSave?controlSaveSlot:null} controlScopeEditable={editable&&!rcdPending&&(!context.localForward||!dirty&&(configuration.destinations.filter(item=>item.protocol==='iec104Server'&&
      item.iec104Server?.commonAddress===selected.iec104Server?.commonAddress).length===1))}
    controlScopeAmbiguous={configuration.destinations.filter(item=>item.protocol==='iec104Server'&&
      item.iec104Server?.commonAddress===selected.iec104Server?.commonAddress).length>1}
    onAdd={addPoint} onAll={()=>void addAllCurrentPoints()} onApplyChannelBatch={applyChannelBatch} onAddPage={addPagePoints} onRemovePage={removePagePoints} onBatch={batchMappings} onInsert={insertForwardPoint} onPlanPaste={planPastedForwardPoints} onApplyPaste={applyPastedForwardPoints} onApplyMapping={applyMapping} onRenumber={renumberMappings} ranges={configuration.iec104Ranges}
    renderAddress={(mapping,point,onPatch)=><ForwardingAddressFields mapping={mapping} sourcePoint={point} protocol={selected.protocol} patrol={selected.udpSender?.payloadProfileId==='ev8000.point.v1'} editable={editable} onPatch={onPatch}/>}/>:<div className="sf-empty">{context.browseForwarding?'暂无已发布转发目标。需要配置时，请先开始编辑。':'请先添加转发目标。'}</div>}</SimpleForwarding></>;

  return <section className="pc-forwarding-panel pc-module-page" aria-label="中心转发草稿">
    {leaveDialog}
    <header className="pc-module-header"><div>{sharedForwarding&&<button type="button" disabled={busy || !!unknown || rcdPending || accessBlocked} onClick={() => setDetailed(false)}>返回转发配置</button>}<h2>{context.business==='forward'?'转发配置':'中心转发配置'}</h2></div><div className="pc-forwarding-actions"><button type="button" disabled={busy || dirty || !!unknown || rcdPending || accessBlocked || !context.revisionId} onClick={() => void load()}>刷新转发配置</button><button type="button" disabled={!editable || !dirty || rcdPending || accessBlocked} onClick={() => void save()}>保存转发草稿</button>{context.business==='forward'&&<button type="button" className="pc-forwarding-primary" disabled={!editable || !page || rcdPending || accessBlocked || context.publicationDenied || !!errors.length} onClick={() => void save(true)}>发布转发</button>}</div></header>
    <div className="pc-module-body pc-module-body--inset">
    {context.business==='forward'&&<button type="button" disabled={busy||dirty||!!unknown||rcdPending} onClick={context.onReturnRuntime}>查看采集状态</button>}
    {context.business==='forward'&&selected&&!selected.enabled&&<p className="pc-forwarding-warning">当前目标处于停用状态；发布后不会发送。完成连接和选点后，请在“目标连接”中启用。</p>}
    {runtimeTarget&&<button type="button" disabled={busy||dirty||!!unknown||rcdPending} onClick={context.onReturnRuntime}>返回运行排障</button>}
    {accessBlocked&&<button type="button" disabled={busy} onClick={()=>{suspended.current=null;setAccessBlocked(false);}}>放弃受限的本地未保存配置</button>}
    {page && <p className="pc-forwarding-muted">草稿 {page.revisionId} · 修订版本 {page.revisionRowVersion} · 转发配置版本 {page.configurationRowVersion}{dirty ? ' · 有未保存改动' : ''}</p>}
    {unknown && <ForwardingUnknownSave operationId={unknown.operationId} busy={busy} onVerify={() => void verify()} onCopy={copyOperationId}/>}
    {(dirty || conflict) && !unknown && <button type="button" disabled={busy || rcdPending} onClick={() => void load()}>放弃本地改动并读取最新配置</button>}
    {configuration && <div className="pc-forwarding-layout"><aside aria-label="转发目标目录"><label>新目标协议<select aria-label="新目标协议" value={newProtocol} disabled={!editable} onChange={event => setNewProtocol(event.target.value)}>{Object.entries(protocolLabels).filter(([key])=>context.business!=='forward'||['iec104Server','udpSender'].includes(key)).map(([key, label]) => <option value={key} key={key}>{label}</option>)}</select></label><button type="button" disabled={!editable || rcdPending || configuration.destinations.length >= 100} onClick={addDestination}>新建转发目标</button>{configuration.destinations.map(destination => <button type="button" className={selectedId === destination.destinationId ? 'is-selected' : ''} key={destination.destinationId} disabled={busy || rcdPending} onClick={() => { setSelectedId(destination.destinationId); setMappingPage(0); }}><span>{destination.name}</span><small>{protocolLabels[destination.protocol]} · {destination.enabled ? '草稿启用' : '草稿停用'}<br/>{destination.nodeId || '待分配节点'}</small></button>)}{!configuration.destinations.length && <p className="pc-forwarding-muted">尚无转发目标</p>}<button type="button" disabled={busy || conflict || !!unknown || rcdPending} onClick={() => void loadSources(false, {nodeId: '', q: ''})}>读取实际采集点表</button></aside>
    <div className="pc-forwarding-details">{selected ? <><h3>转发目标详情</h3><ForwardingWorkflow step={step} onStepChange={setStep} locked={busy || rcdPending} notice={rcdPending ? "请先加入或放弃尚未完成的 RCD 选择，再切换步骤。" : "正在读取或保存转发配置，请稍候。"}>
      {step === 0 && <><div className="pc-forwarding-fields"><label>目标名称<input aria-label="目标名称" value={selected.name} maxLength="128" disabled={!editable} onChange={event => patchDestination({name: event.target.value})}/></label><label>执行节点<select aria-label="执行节点" disabled={!editable || !sourceReady} value={selected.nodeId} onChange={event => patchDestination({nodeId: event.target.value})}><option value="">待分配节点</option>{selected.nodeId && !nodes.includes(selected.nodeId) && <option value={selected.nodeId}>{selected.nodeId}（来源尚未核验）</option>}{nodes.map(nodeId => <option value={nodeId} key={nodeId}>{nodeId}</option>)}</select></label><label className="pc-forwarding-check"><input type="checkbox" aria-label="启用草稿目标" checked={selected.enabled} disabled={!editable || !selected.nodeId} onChange={event => patchDestination({enabled: event.target.checked})}/>启用草稿目标</label></div><div className="pc-forwarding-section"><h4>{selected.protocol === 'udpSender' ? '发送连接' : '监听连接'}</h4><div className="pc-forwarding-fields">{selected.protocol === 'udpSender' ? <>{field('远端 IP', 'remoteAddress')}{field('远端端口', 'remotePort', {number: true, min: 1, max: 65535})}{selected.udpSender.payloadProfileId==='ev8000.point.v1' && <>{field('巡视站号', 'stationId', {number: true, min: 0, max: 65535})}{field('站时区', 'timestampZone')}<label>无源时标时<select value={selected.udpSender.missingSourceTime} disabled={!editable} onChange={event=>patchSettings({missingSourceTime:event.target.value})}><option value="sendTime">使用发送时刻</option><option value="reject">不发送</option></select></label></>}</> : <>{field('监听 IP', 'listenAddress')}{field('监听端口', 'port', {number: true, min: 1, max: 65535})}</>}{selected.protocol === 'iec104Server' && field('公共地址 CA', 'commonAddress', {number: true, min: 1, max: 65535})}{selected.protocol === 'modbusTcpServer' && field('默认单元 ID', 'defaultUnitId', {number: true, min: 1, max: 247})}</div>{selected.protocol==='iec104Server'&&<div className="sf-allowed-clients"><strong>允许连接的接收方 IP</strong>{!Object.hasOwn(selected.iec104Server,'allowedClientAddresses')&&<p>现有目标未设置接收方限制。</p>}{(selected.iec104Server.allowedClientAddresses||[]).map((address,index)=><div className="sf-allowed-row" key={index}><input aria-label={`允许连接的接收方 IP ${index+1}`} value={address} disabled={!editable} onChange={event=>{const next=[...selected.iec104Server.allowedClientAddresses];next[index]=event.target.value;patchSettings({allowedClientAddresses:next});}}/><button type="button" disabled={!editable} onClick={()=>patchSettings({allowedClientAddresses:selected.iec104Server.allowedClientAddresses.filter((_,i)=>i!==index)})}>移除</button></div>)}<button type="button" disabled={!editable||(selected.iec104Server.allowedClientAddresses||[]).length>=64} onClick={()=>patchSettings({allowedClientAddresses:[...(selected.iec104Server.allowedClientAddresses||[]),'']})}>添加接收方 IP</button></div>}<details><summary>高级连接参数</summary><div className="pc-forwarding-fields">{selected.protocol === 'udpSender' ? <>{field('本地 IP', 'localAddress')}{field('本地端口（0 自动分配）', 'localPort', {number: true, min: 0, max: 65535})}{field('最大报文字节', 'maximumDatagramBytes', {number: true, min: 256, max: 65507})}{field('批窗口 ms', 'batchWindowMs', {number: true, min: 0, max: 1000})}{field('每批最多点数', 'maximumPointsPerBatch', {number: true, min: 1, max: 512})}<label>确认模式<select disabled={!editable} value={selected.udpSender.ackMode} onChange={event => patchSettings({ackMode: event.target.value})}><option value="none">无确认</option><option value="required">需要接收确认</option></select></label>{field('确认超时 ms', 'ackTimeoutMs', {number: true, min: 100, max: 60000})}{field('最大重试次数', 'maximumRetries', {number: true, min: 0, max: 10})}{field('最大待确认批数', 'maximumPendingBatches', {number: true, min: 1, max: 4096})}</> : <>{field('最大连接数', 'maximumConnections', {number: true, min: 1, max: 64})}{selected.protocol === 'iec104Server' && <>{field('站时区', 'stationTimeZone')}<label className="pc-forwarding-check"><input type="checkbox" checked={selected.iec104Server.independentSessions} disabled={!editable} onChange={event => patchSettings({independentSessions: event.target.checked})}/>独立会话</label><label className="pc-forwarding-check"><input type="checkbox" checked={selected.iec104Server.interrogationEnabled} disabled={!editable} onChange={event => patchSettings({interrogationEnabled: event.target.checked})}/>允许总召</label></>}</>}</div></details></div></>}
      {step === 1 && <><div className="pc-forwarding-heading"><h4>选择采集或计算源点</h4><div className="pc-forwarding-actions"><button type="button" disabled={busy || conflict || !!unknown || rcdPending} onClick={() => void loadSources()}>刷新源点与通道</button><button type="button" disabled={busy || conflict || !!unknown || rcdPending || !sourceTrail.length} onClick={() => void loadSources('previous')}>上一页源点</button><span>第 {sourceTrail.length + 1} 页</span><button type="button" disabled={busy || conflict || !!unknown || rcdPending || !pointCursor} onClick={() => void loadSources(true)}>下一页源点</button></div></div>{context.business==='forward'&&<div className="pc-forwarding-actions"><button type="button" disabled={!editable || !sourceReady || !selected.nodeId || rcdPending} onClick={() => void addAllCurrentPoints()}>全选当前节点采集点</button><span>只选择该节点当前已有点，新增采集点不会自动转发；其他节点需分别配置。</span></div>}<div className="pc-forwarding-actions"><label>按点名或逻辑点 ID 查询<input aria-label="按点名或逻辑点 ID 查询" value={pointSearch} maxLength="128" onChange={event => setPointSearch(event.target.value)} placeholder="由服务端查询当前节点的源点"/></label><button type="button" disabled={busy || conflict || !!unknown || rcdPending} onClick={() => void loadSources()}>查询源点</button></div>{context.business==='forward'&&<div className="pc-forwarding-actions"><label>本页点类型<select value={pointTypeFilter} onChange={event=>setPointTypeFilter(event.target.value)}><option value="">全部类型</option>{Object.entries(pointLabels).map(([key,label])=><option key={key} value={key}>{label}</option>)}</select></label><label>本页采集通道<select value={sourceChannelFilter} onChange={event=>setSourceChannelFilter(event.target.value)}><option value="">全部通道</option>{pageChannels.map(channel=><option key={channel} value={channel}>{channel}</option>)}</select></label></div>}<p className="pc-forwarding-muted">当前查询本页 {points.length} 个逻辑点、{nodes.length} 个执行节点候选。{sourceQuery.nodeId ? ` 执行节点 ${sourceQuery.nodeId}。` : ' 所有执行节点。'}{sourceQuery.q ? ` 检索“${sourceQuery.q}”。` : ''}</p><div className="pc-forwarding-points">{filteredPoints.slice(0, 100).map(point => { const check = sourceEligibility(point, selected.nodeId); const already = mappings.some(mapping => mapping.sourcePointId === point.id); return <div className="pc-forwarding-point" key={point.id}><div><strong>{point.name}</strong><br/><small>{point.id}</small></div><span>{point.sourceKind==='calculated'?'中心计算 · ':''}{pointLabels[point.type] || point.type} · {point.unit || '无单位'}</span><div><button type="button" aria-label={`添加源点 ${point.name}`} disabled={!editable || rcdPending || !sourceReady || !selected.nodeId || !check.eligible || already || mappings.length >= (context.business==='forward'?200000:2048)} onClick={() => addPoint(point)}>{already ? '已映射' : '添加映射'}</button><small>{check.eligible ? check.nodeId : check.reason}</small></div></div>; })}{!filteredPoints.length && <p className="pc-forwarding-muted">没有可选源点。</p>}{filteredPoints.length > 100 && <p className="pc-forwarding-muted">当前页显示前 100 个，请按点名或 ID 缩小服务端查询范围。</p>}</div>
      <div className="pc-forwarding-section"><h4>从 CSV 添加映射 <HelpTooltip label="CSV 文件格式" content="使用 UTF-8，仅匹配当前页源点的逻辑点 ID。IEC 104 表头为 pointId,ioa,typeId，UDP 表头为 pointId,key。不支持引号或空行。"/></h4><label>选择转发点表<input aria-label="选择转发点表" type="file" accept=".csv,text/csv" disabled={!editable || !sourceReady || rcdPending || !selected.nodeId || !['iec104Server','udpSender'].includes(selected.protocol)} onChange={event=>{const file=event.target.files[0];event.target.value='';void importCsv(file);}}/></label></div>
      <Iec104Ranges configuration={configuration} destination={selected} points={points} editable={editable && !rcdPending} onChange={value=>update(()=>value)}/>
      <RcdImport key={`${selectedId}:${page.revisionRowVersion}`} client={client} page={page} points={points} selected={selected} configuration={configuration} editable={editable} sourceReady={sourceReady} onFailure={failure} onPendingChange={setRcdPending} onImport={result=>{setConfiguration(result.configuration);setKnownPoints(previous=>[...new Map([...previous,...points].map(point=>[point.id,point])).values()]);setMappingPage(0);}}/>
      <div className="pc-forwarding-section"><h4>输出地址 · {mappings.length} 个映射</h4>{context.business==='forward'&&<label>搜索已选点 ID、已读取点名或输出地址<input aria-label="搜索已选点" value={mappingSearch} onChange={event=>{setMappingSearch(event.target.value);setMappingPage(0);}}/></label>}{filteredMappings.slice(mappingPage * 32, (mappingPage + 1) * 32).map(mapping => { const point = knownPoints.find(item => item.id === mapping.sourcePointId); return <div className="pc-forwarding-mapping" key={mapping.mappingId}><div className="pc-forwarding-heading"><div><strong>{point?.name || mapping.sourcePointId}</strong><br/><small>{pointLabels[mapping.expectedPointType]} · {point?.unit || '无单位'} · {mapping.sourcePointId}</small></div><label className="pc-forwarding-check"><input type="checkbox" checked={mapping.enabled} disabled={!editable || !mappingCanRun(mapping, selected) && !mapping.enabled} onChange={event => patchMapping(mapping.mappingId, {enabled: event.target.checked && mappingCanRun(mapping, selected)})}/>启用草稿映射</label></div>{!mappingCanRun(mapping, selected) && <p className="pc-forwarding-warning">候选地址暂不可启用：当前来源与输出类型不相容。</p>}<ForwardingAddressFields mapping={mapping} sourcePoint={point} protocol={selected.protocol} patrol={selected.udpSender?.payloadProfileId==='ev8000.point.v1'} editable={editable} onPatch={(key, values) => patchAddress(mapping, key, values)}/><details><summary>转换与映射身份</summary><div className="pc-forwarding-fields"><label>转换方式<select aria-label="转换方式" value={mapping.operation} disabled={!editable} onChange={event => patchMapping(mapping.mappingId, {operation: event.target.value, scale: 1, offset: 0})}><option value="direct">直接映射</option>{selected.udpSender?.payloadProfileId!=='ev8000.point.v1' && mapping.expectedPointType === 'single_point' && <option value="boolInvert">单点取反</option>}{selected.udpSender?.payloadProfileId!=='ev8000.point.v1' && mapping.expectedPointType === 'analog' && !(point?.sourceKind==='calculated'?point.valueType==='int64':[11, 12, 35].includes(point?.inputs.find(input => input.enabled)?.typeId)) && <option value="scaleOffset">比例与偏移</option>}</select></label>{mapping.operation === 'scaleOffset' && <><label>比例<input type="number" step="any" value={mapping.scale} disabled={!editable} onChange={event => patchMapping(mapping.mappingId, {scale: Number(event.target.value)})}/></label><label>偏移<input type="number" step="any" value={mapping.offset} disabled={!editable} onChange={event => patchMapping(mapping.mappingId, {offset: Number(event.target.value)})}/></label></>}</div><code>{mapping.mappingId}</code></details><button type="button" disabled={!editable} onClick={() => { update(next => ({...next, mappings: next.mappings.filter(item => item.mappingId !== mapping.mappingId)})); setMappingPage(0); }}>移除草稿映射</button></div>; })}<div className="pc-forwarding-actions"><button type="button" disabled={!mappingPage} onClick={() => setMappingPage(value => value - 1)}>上一页映射</button><span>第 {mappingPage + 1} 页，每页最多 32 个</span><button type="button" disabled={(mappingPage + 1) * 32 >= filteredMappings.length} onClick={() => setMappingPage(value => value + 1)}>下一页映射</button></div></div></>}
      {step === 2 && <><h4>发送策略</h4><div className="pc-forwarding-fields"><label>发送方式<select aria-label="发送方式" disabled={!editable} value={selected.sendPolicy.mode} onChange={event => patchPolicy({mode: event.target.value})}>{Object.entries(sendModeLabels).map(([key, label]) => <option value={key} key={key}>{label}</option>)}</select></label><label>周期 ms<input aria-label="周期 ms" type="number" min="100" max="86400000" value={selected.sendPolicy.intervalMs} disabled={!editable} onChange={event => patchPolicy({intervalMs: Number(event.target.value)})}/></label><label>模拟量死区<input aria-label="模拟量死区" type="number" min="0" step="any" value={selected.sendPolicy.deadband} disabled={!editable} onChange={event => patchPolicy({deadband: Number(event.target.value)})}/></label></div><div className="pc-forwarding-section"><h4>质量信息策略</h4><div className="pc-forwarding-fields"><label>无法编码完整质量时<select aria-label="质量信息策略" value={selected.qualityLossPolicy} disabled={!editable} onChange={event => patchDestination({qualityLossPolicy: event.target.value})}><option value="reject">拒绝有质量损失的输出</option><option value="allowWithDiagnostic">允许并记录质量损失诊断</option></select></label></div></div></>}
      {step === 3 && <><h4>检查与保存</h4><button type="button" className="pc-forwarding-primary" disabled={!editable || !dirty || rcdPending} onClick={() => void save()}>保存转发草稿</button><div className="pc-forwarding-section"><h4>中心已发布配置</h4><button type="button" disabled={busy || !!unknown} onClick={() => void readPublished()}>读取已发布转发配置</button>{published && <p>已发布修订 {published.revisionId} · 修订版本 {published.revisionRowVersion} · 配置版本 {published.configurationRowVersion} · {published.configuration.destinations.length} 个目标</p>}</div></>}
      </ForwardingWorkflow><details><summary>目标稳定身份与并发版本</summary><code>{selected.destinationId}</code></details><button type="button" disabled={!editable || rcdPending} onClick={() => { update(next => withIec104Ranges(withoutControlDestination({...next, destinations: next.destinations.filter(item => item.destinationId !== selectedId), mappings: next.mappings.filter(item => item.destinationId !== selectedId)},selectedId), (next.iec104Ranges || []).filter(item=>item.destinationId !== selectedId))); setSelectedId(''); }}>移除目标及其草稿映射</button>
    </> : <p className="pc-forwarding-muted">未选择转发目标</p>}</div></div>}
    </div>
  </section>;
}

export function ForwardingAddressFields({mapping, sourcePoint, protocol, patrol=false, editable, onPatch}) {
  const input=sourcePoint?.inputs?.find(input=>input.enabled);
  const integerAnalog = sourcePoint ? (sourcePoint.sourceKind==='calculated'?sourcePoint.valueType==='int64':[11, 12, 35].includes(sourcePoint.inputs?.find(input => input.enabled)?.typeId)) : [11,35].includes(mapping.iec104Address?.typeId) || ['int16', 'int32'].includes(mapping.modbusAddress?.valueEncoding);
  const typedOptions=(plain,timed,plainLabel,timedLabel)=>[
    [plain,plainLabel],...(!sourcePoint||input?.typeId===timed||mapping.iec104Address?.typeId===timed?[[timed,timedLabel]]:[])];
  if (protocol === 'iec104Server') return <div className="pc-forwarding-fields"><label>输出 IOA<input aria-label="输出 IOA" type="number" min="1" max="16777215" value={mapping.iec104Address.ioa} disabled={!editable} onChange={event => onPatch('iec104Address', {ioa: Number(event.target.value)})}/></label><label>IEC 104 输出类型<select aria-label="IEC 104 输出类型" disabled={!editable} value={mapping.iec104Address.typeId} onChange={event => onPatch('iec104Address', {typeId: Number(event.target.value)})}>{(mapping.expectedPointType === 'single_point' ? [[1, '1 · 单点（无时标）'], [30, '30 · 单点 + CP56']] : mapping.expectedPointType === 'double_point' ? typedOptions(3,31,'3 · 双点（无时标）','31 · 双点 + CP56') : mapping.expectedPointType==='counter' ? typedOptions(15,37,'15 · 累计量（无时标）','37 · 累计量 + CP56') : integerAnalog ? typedOptions(11,35,'11 · 有符号 16 位（无时标）','35 · 有符号 16 位 + CP56') : [[13, '13 · 短浮点（无时标）'], [36, '36 · 短浮点 + CP56']]).map(([key, label]) => <option key={key} value={key}>{label}</option>)}</select></label></div>;
  if (protocol === 'udpSender') return <div className="pc-forwarding-fields"><label>UDP 输出键<input aria-label="UDP 输出键" value={mapping.udpAddress.key} maxLength="128" disabled={!editable} onChange={event => onPatch('udpAddress', {key: event.target.value})}/></label>{patrol&&<label>巡视监控索引<input aria-label="巡视监控索引" type="number" min="0" max="65535" value={mapping.udpAddress.monitorIndex} disabled={!editable} onChange={event=>onPatch('udpAddress',{monitorIndex:Number(event.target.value)})}/></label>}</div>;
  const address = mapping.modbusAddress, bit = mapping.expectedPointType === 'single_point';
  const options = bit ? [['boolean', '布尔']] : mapping.expectedPointType === 'double_point' ? [['uint16', '无符号 16 位（双点状态码）']] : integerAnalog ? [['int16', '有符号 16 位'], ['int32', '有符号 32 位']] : [['float64', '64 位浮点']];
  return <div className="pc-forwarding-fields"><label>单元 ID<input aria-label="单元 ID" type="number" min="1" max="247" value={address.unitId} disabled={!editable} onChange={event => onPatch('modbusAddress', {unitId: Number(event.target.value)})}/></label><label>Modbus 数据表<select aria-label="Modbus 数据表" value={address.table} disabled={!editable} onChange={event => onPatch('modbusAddress', {table: event.target.value})}>{(bit ? [['coil', '线圈'], ['discreteInput', '离散输入']] : [['inputRegister', '输入寄存器'], ['holdingRegister', '保持寄存器']]).map(([key, label]) => <option key={key} value={key}>{label}</option>)}</select></label><label>起始偏移（从 0 开始）<input aria-label="起始偏移（从 0 开始）" type="number" min="0" max="65535" value={address.offset} disabled={!editable} onChange={event => onPatch('modbusAddress', {offset: Number(event.target.value)})}/></label><label>编码<select aria-label="编码" value={address.valueEncoding} disabled={!editable} onChange={event => onPatch('modbusAddress', {valueEncoding: event.target.value, registerCount: event.target.value === 'float64' ? 4 : event.target.value === 'int32' ? 2 : 1})}>{options.map(([key, label]) => <option key={key} value={key}>{label}</option>)}</select></label><label>字序<select aria-label="字序" value={address.wordOrder} disabled={!editable} onChange={event => onPatch('modbusAddress', {wordOrder: event.target.value})}><option value="mostSignificantFirst">高字在前</option><option value="leastSignificantFirst">低字在前</option></select></label><label>字节序<select aria-label="字节序" value={address.byteOrder} disabled={!editable} onChange={event => onPatch('modbusAddress', {byteOrder: event.target.value})}><option value="bigEndian">大端</option><option value="littleEndian">小端</option></select></label></div>;
}
