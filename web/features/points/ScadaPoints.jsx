import React, {useEffect, useMemo, useRef, useState} from 'react';
import {PointList, PointDetail, PointEditor} from '@powercomm/point-ui/v1';
import {defaultPoint, pointTypeLabel} from '@powercomm/point-ui/model';
import {createScadaPointClient} from './scada-client.mjs';
import {savePointUnits} from './bulk-units.mjs';
import {saveSwitchStates} from './bulk-switch-states.mjs';
import {savePointHistory} from './bulk-history.mjs';
import {UnboundPointEditor} from './UnboundPointEditor.jsx';
import {CalculationEditor} from '../calculations/CalculationEditor.jsx';
import {Badge, Dialog, Icon} from '../../shared/ui/engineering-ui.jsx';
const idPattern = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/;
const clone = value => structuredClone(value);
export function ScadaPoints({context, embedded = false, fixedChannelId, onEditorChange}) {
  const [revisionId, setRevisionId] = useState(context.revisionId || '');
  const [channelId, setChannelId] = useState('');
  const [page, setPage] = useState(null);
  const [selected, setSelected] = useState('');
  const [editor, setEditor] = useState(null);
  const [editing, setEditing] = useState(false);
  const [unitSelection,setUnitSelection]=useState([]),[bulkUnit,setBulkUnit]=useState(''),[bulkOpen,setBulkOpen]=useState(false);
  const [bulkHistoryOpen,setBulkHistoryOpen]=useState(false),[bulkHistoryEnabled,setBulkHistoryEnabled]=useState(true);
  const [bulkStateOpen,setBulkStateOpen]=useState(false),[zeroIsOpen,setZeroIsOpen]=useState(null),[bulkOpenValue,setBulkOpenValue]=useState(''),[bulkClosedValue,setBulkClosedValue]=useState('');
  const [busy, setBusy] = useState(false);
  const [search, setSearch] = useState('');
  const [appliedSearch, setAppliedSearch] = useState('');
  const [verificationOpen, setVerificationOpen] = useState(false);
  const [unknownPoint,setUnknownPoint]=useState(null),[readback,setReadback]=useState(null);
  const focusAfterSave = useRef('');
  const refreshButton = useRef(null);
  const [message, setMessage] = useState('填写草稿修订 ID，读取点表后可新增或编辑逻辑点。');
  const [failure, setFailure] = useState(false);
  const sequence = useRef(0), controller = useRef(null), lastCursor = useRef('');
  const client = useMemo(() => createScadaPointClient(context), [context.projectId, context.csrfToken]);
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
  useEffect(() => {editorChange.current?.(!!editor || bulkOpen || bulkHistoryOpen || bulkStateOpen);}, [!!editor, bulkOpen, bulkHistoryOpen, bulkStateOpen]);
  useEffect(() => {
    const next = {projectId: context.projectId, csrfToken: context.csrfToken, epoch: context.epoch,
      revisionId: context.revisionId || '', embedded, fixedChannelId};
    const previous = previousContext.current;
    const scopeChanged = !previous || Object.keys(next).some(key => next[key] !== previous[key]);
    previousContext.current = next;
    cancel(); setPage(null);
    if (scopeChanged) {
      lastCursor.current = ''; setRevisionId(next.revisionId); setChannelId('');
      setEditor(null); setEditing(false); setSelected(''); setSearch(''); setAppliedSearch(''); setVerificationOpen(false);
      setUnknownPoint(null);setReadback(null);setUnitSelection([]);setBulkOpen(false);setBulkHistoryOpen(false);setBulkStateOpen(false);
    }
    if (embedded && idPattern.test(next.revisionId)) {
      // A refresh keeps the current batch and unsaved editor for conflict review.
      void load(false, scopeChanged, true, next.revisionId, fixedChannelId ?? '', scopeChanged ? '' : appliedSearch);
    }
    return () => {sequence.current++; controller.current?.abort();};
  }, [context.projectId, context.csrfToken, context.epoch, context.revisionId,
    context.refreshVersion, context.editable, embedded, fixedChannelId]);
  function begin() {controller.current?.abort(); controller.current = new AbortController(); setBusy(true); setFailure(false); return ++sequence.current;}
  function error(reason) {
    if (reason.status === 401) {context.onSessionExpired(); return;}
    setFailure(true);
    setMessage(reason.status === 409 ? '草稿或点位已被修改，编辑内容已保留。请重新读取并核对后再保存。' : reason.message || '结果未知，请重新读取点表核验。');
  }
  async function load(more = false, first = false, automatic = false,
    requestedRevisionId = effectiveRevisionId, requestedChannelId = effectiveChannelId, requestedText = appliedSearch) {
    if (!context.editable || (!automatic && busy)) return;
    if (!idPattern.test(requestedRevisionId) || (requestedChannelId && !idPattern.test(requestedChannelId))) {
      setFailure(true); setMessage('请填写有效的草稿修订 ID 和可选通道 ID。'); return;
    }
    const requestScope = scope;
    const serial = begin();
    try {
      const afterPointId = first ? '' : more ? page.nextAfterPointId : page?.afterPointId || lastCursor.current;
      const result = await client.list(requestedRevisionId, {afterPointId, channelId: requestedChannelId, text: requestedText}, controller.current.signal);
      if (serial !== sequence.current || requestScope !== activeScope.current) return;
      if (more && result.revisionRowVersion !== page.revisionRowVersion) {
        lastCursor.current = ''; setPage(null); throw new Error('草稿版本已变化，请重新读取第一页。');
      }
      lastCursor.current = afterPointId; setPage({...result, afterPointId});setUnitSelection([]);
      setMessage(embedded ? '本页点表已刷新。' : `已读取草稿版本 ${result.revisionRowVersion}。输入绑定和历史策略在发布后才生效。`);
    } catch (reason) {if (serial === sequence.current && requestScope === activeScope.current) {setPage(null); error(reason);}}
    finally {if (serial === sequence.current && requestScope === activeScope.current) setBusy(false);}
  }
  async function save(point) {
    if (!page || busy || !context.editable || unknownPoint) return;
    const afterPointId = editing ? page.afterPointId || '' : '';
    const requestScope = scope;
    const serial = begin(); let committed = false;
    try {
      const stored = await client.save(effectiveRevisionId, page.revisionRowVersion, point, editing, controller.current.signal);
      if (serial !== sequence.current || requestScope !== activeScope.current) return;
      committed = true; if (embedded) focusAfterSave.current = requestScope; setEditor(null);setUnknownPoint(null);setReadback(null); setSelected(stored.id); setSearch(''); setAppliedSearch(''); setPage(null); context.onChanged(effectiveRevisionId);
      const result = await client.list(effectiveRevisionId, {afterPointId, channelId: effectiveChannelId}, controller.current.signal);
      if (serial !== sequence.current || requestScope !== activeScope.current) return;
      lastCursor.current = afterPointId; setPage({...result, afterPointId});setUnitSelection([]);
      setMessage(embedded ? `“${stored.name || stored.id}”已保存。` : `逻辑点 ${stored.id} 草稿已保存。移除输入不会删除逻辑点；请重新生成或上传工件并独立发布。`);
    } catch (reason) {
      if (serial === sequence.current && requestScope === activeScope.current) {
        setPage(null);
        if (!committed && [0, 502, 503].includes(reason.status)) {
          if(!editing&&point.sourceKind==='unbound'){setUnknownPoint({pointId:point.id,scope:requestScope});setReadback(null);}
          context.onChanged(effectiveRevisionId);
        }
        if (committed && reason.status !== 401) {
          setFailure(true); setMessage(`逻辑点 ${point.id} 已保存；列表刷新失败，请重新读取。`);
        } else error(reason);
      }
    } finally {if (serial === sequence.current && requestScope === activeScope.current) setBusy(false);}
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
  useEffect(() => {
    if (!focusAfterSave.current || busy || editor) return;
    const savedScope = focusAfterSave.current;
    focusAfterSave.current = '';
    if (embedded && savedScope === scope) refreshButton.current?.focus({preventScroll: true});
  }, [busy, editor, scope, embedded]);
  const point = page?.points.find(item => item.id === selected);
  const latest = editor && page?.points.find(item => item.id === editor.id);
  const canEdit = context.editable && !!page && !busy;
  const selectedStatePoints=page?.points.filter(point=>unitSelection.includes(point.id))||[];
  const selectedStateType=selectedStatePoints.length&&selectedStatePoints.every(point=>point.type===selectedStatePoints[0].type)?selectedStatePoints[0].type:'';
  const changeScope = change => {cancel(); lastCursor.current = ''; setPage(null); change();};
  const inputsFor = value => effectiveChannelId ? value.inputs.filter(input => input.channelId === effectiveChannelId) : value.inputs;
  const visiblePoints = useMemo(() => {
    if (context.business === 'central') return page?.points || [];
    const query = search.trim().toLocaleLowerCase();
    return (page?.points || []).filter(value => !query || [value.name, value.id, value.unit,
      ...inputsFor(value).flatMap(input => [input.channelId, input.ioa])].join(' ').toLocaleLowerCase().includes(query));
  }, [page, search, effectiveChannelId, context.business]);
  function searchAllPoints() {
    if (!context.editable || busy || editor || bulkOpen || bulkHistoryOpen || bulkStateOpen) return;
    const text = search.trim();
    if (text.length > 128 || /[\x00-\x1f]/.test(text)) {setFailure(true);setMessage('搜索内容不能超过 128 个字符或包含控制字符。');return;}
    lastCursor.current = ''; setAppliedSearch(text); setPage(null); setUnitSelection([]); setSelected('');
    void load(false, true, false, effectiveRevisionId, effectiveChannelId, text);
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
  function addPoint() {
    if (!canEdit || editor) return;
    const value = defaultPoint();
    if (effectiveChannelId) value.inputs[0].channelId = effectiveChannelId;
    setEditing(false); setVerificationOpen(false); setEditor(value);
  }
  function addUnboundPoint() {
    if(!canEdit||editor||effectiveChannelId)return;
    setEditing(false);setVerificationOpen(false);setUnknownPoint(null);setReadback(null);
    setEditor({...defaultPoint(),sourceKind:'unbound',inputs:[],historyPolicy:null});
  }
  function editPoint(value) {
    if (!canEdit || editor) return;
    setSelected(value.id); setEditing(true); setVerificationOpen(false); setEditor(clone(value));
  }
  const closeEditor = () => {if (!busy){setEditor(null);setUnknownPoint(null);setReadback(null);}};
  const tableSelectedId = visiblePoints.some(value => value.id === selected) ? selected : visiblePoints[0]?.id;
  const newerPointVersion = !!(editor && editing && latest && latest.rowVersion !== editor.rowVersion);
  useEffect(() => {
    if (embedded && editor && (failure || newerPointVersion)) setVerificationOpen(true);
  }, [embedded, !!editor, failure, newerPointVersion]);
  const editorForm = editor && (!editing&&editor.sourceKind==='unbound'
    ? <UnboundPointEditor value={editor} onChange={setEditor} onSave={save} onCancel={closeEditor} busy={busy} canSave={canEdit&&!unknownPoint}/>
    : <PointEditor centralHistory={context.business==='central'} value={editor} onChange={setEditor} onSave={save} onCancel={closeEditor} busy={busy} editing={editing} allowEmptyInputs={editing || editor.inputProtocol === 'iec61850'} typeOptions={editor.inputProtocol === 'iec61850' ? [{value:'single_point',label:'单点状态'},{value:'analog',label:'模拟量'}] : undefined} inputProtocolOptions={[{value:'iec104',label:'IEC104'},{value:'iec61850',label:'IEC61850 MMS（高级模型）'}]} canSave={canEdit&&!unknownPoint && (!editing || (latest?.rowVersion === editor.rowVersion && latest?.type === editor.type))} saveLabel={embedded ? '保存' : undefined} hint={embedded ? '保存的配置，发布后生效。' : undefined}/>);
  const unknownView=unknownPoint&&<section className="pc-point-hint" aria-label="未绑定点保存结果核查"><p>原逻辑点 ID：{unknownPoint.pointId}。保存结果未知，已停止再次保存；请按原 ID 读取当前定义核对。</p><button className="pc-point-button" type="button" disabled={busy||!context.editable} onClick={checkUnknownPoint}>按原逻辑点 ID 核对</button>{readback&&<><PointDetail centralHistory={context.business==='central'} point={readback}/><button className="pc-point-button" type="button" disabled={busy} onClick={()=>{setEditor(clone(readback));setEditing(true);setUnknownPoint(null);setReadback(null);setPage(null);setMessage('已采用读回定义，请重新读取点表核验当前草稿与点位版本后编辑。');}}>采用读回定义，转入编辑</button></>}</section>;
  const rebase = editor && editing && latest && latest.rowVersion !== editor.rowVersion && <p className={embedded ? 'eg-inline-alert' : 'pc-point-hint'}>点位版本已变化，请核对最新输入与历史策略。<button className={embedded ? 'eg-button' : 'pc-point-button'} id="draft-point-rebase" type="button" disabled={busy || latest.type !== editor.type} onClick={()=>{setSelected(editor.id);setEditor({...editor,rowVersion:latest.rowVersion});}}>以新版本继续编辑</button></p>;
  if (embedded) return <div className="eg-device-points eg-config-data">
    <section className="eg-list-pane">
      <input id="draft-point-version" type="hidden" readOnly value={page?.revisionRowVersion || ''}/>
      <div className="eg-pane-heading">
        <div><h2>{effectiveChannelId ? '本设备点表' : '工程总点表'} <button className="eg-icon-button" id="draft-point-check" ref={refreshButton} type="button" title="重新读取本页点表" aria-label="重新读取点表" disabled={!context.editable || busy || bulkHistoryOpen || bulkStateOpen} onClick={()=>load()}><Icon name="refresh" size={16}/></button></h2><p>{effectiveChannelId || '全部设备'} · {page ? `本页 ${page.points.length} 个逻辑点` : busy ? '正在读取' : '待读取'}</p></div>
        <div className="eg-toolbar eg-point-toolbar eg-data-toolbar">
          <label className="eg-search"><Icon name="search"/><input type="search" value={search} onChange={event=>setSearch(event.target.value)} onKeyDown={event=>{if(context.business==='central'&&event.key==='Enter'){event.preventDefault();searchAllPoints();}}} aria-label={context.business==='central'?'搜索完整点表':effectiveChannelId ? '搜索本设备当前页点表' : '搜索工程当前页点表'} placeholder={context.business==='central'?'搜索名称或点位 ID':'搜索名称、地址或单位'}/></label>
          {context.business==='central'&&<button className="eg-button" type="button" disabled={!context.editable||busy||!!editor||bulkOpen||bulkHistoryOpen||bulkStateOpen} onClick={searchAllPoints}>搜索</button>}
          <button className="eg-button primary" id="draft-point-new" type="button" disabled={!canEdit || !!editor || bulkOpen || bulkHistoryOpen || bulkStateOpen} onClick={addPoint}><Icon name="plus"/>添加点</button>
          {!effectiveChannelId&&<button className="eg-button" id="draft-point-new-unbound" type="button" disabled={!canEdit||!!editor||bulkHistoryOpen||bulkStateOpen} onClick={addUnboundPoint}>新建未绑定点</button>}
        </div>
      </div>
      <div className="eg-toolbar"><button type="button" className="eg-button" disabled={!canEdit||!!editor||bulkHistoryOpen||bulkStateOpen||!unitSelection.length} onClick={()=>setBulkOpen(true)}>批量设置单位（{unitSelection.length}）</button>{context.business==='central'&&<button type="button" className="eg-button" disabled={!canEdit||!!editor||bulkOpen||bulkStateOpen||!unitSelection.length} onClick={()=>setBulkHistoryOpen(true)}>批量设置历史（{unitSelection.length}）</button>}{context.business==='central'&&<button type="button" className="eg-button" disabled={!canEdit||!!editor||bulkOpen||bulkHistoryOpen||bulkStateOpen||!unitSelection.length} onClick={()=>{setZeroIsOpen(null);setBulkOpenValue('');setBulkClosedValue('');setBulkStateOpen(true);}}>批量设置开关状态（{unitSelection.length}）</button>}<span>仅修改本页勾选点位；保存草稿后需发布。{context.business==='central'&&appliedSearch&&` 当前搜索：${appliedSearch}`}</span></div>
      {bulkOpen&&<section className="pc-point-hint" aria-label="批量设置单位"><label>单位（留空表示清除）<input aria-label="批量单位" value={bulkUnit} maxLength={32} disabled={busy} onChange={e=>setBulkUnit(e.target.value)}/></label><p>将为勾选的 {unitSelection.length} 个点位设置人工单位。逐点保存，遇到冲突或未知结果立即停止。</p><button type="button" disabled={!canEdit||!unitSelection.length} onClick={()=>void saveUnits()}>保存选中点位单位</button><button type="button" disabled={busy} onClick={()=>setBulkOpen(false)}>取消</button></section>}
      {bulkStateOpen&&<section className="pc-point-hint" aria-label="批量设置开关状态">
        {!['single_point','double_point','enumeration'].includes(selectedStateType)?<p role="alert">请选择相同类型的单点、双点或枚举点。</p>:selectedStateType==='enumeration'?<div className="pc-point-fields"><label>分位源值<input aria-label="批量分位源值" value={bulkOpenValue} maxLength={64} disabled={busy} onChange={e=>setBulkOpenValue(e.target.value)}/></label><label>合位源值<input aria-label="批量合位源值" value={bulkClosedValue} maxLength={64} disabled={busy} onChange={e=>setBulkClosedValue(e.target.value)}/></label></div>:<label>{selectedStateType==='single_point'?'单点':'双点'}状态含义<select aria-label={selectedStateType==='single_point'?'单点状态含义':'双点状态含义'} value={zeroIsOpen===null?'':zeroIsOpen?'zero-open':'zero-closed'} disabled={busy} onChange={e=>setZeroIsOpen(e.target.value===''?null:e.target.value==='zero-open')}><option value="">请选择</option><option value="zero-open">{selectedStateType==='single_point'?'0 为分，1 为合':'off 为分，on 为合'}</option><option value="zero-closed">{selectedStateType==='single_point'?'0 为合，1 为分':'off 为合，on 为分'}</option></select></label>}
        <p>仅处理本页勾选的同类型点。请按现场点表确认选中点具有相同含义；保存后覆盖这些点已有状态配置。逐点保存，遇到冲突或未知结果立即停止。</p>
        <button type="button" disabled={!canEdit||!selectedStatePoints.length||!['single_point','double_point','enumeration'].includes(selectedStateType)||(selectedStateType==='enumeration'?(!bulkOpenValue.trim()||!bulkClosedValue.trim()||bulkOpenValue.trim()===bulkClosedValue.trim()):zeroIsOpen===null)} onClick={()=>void saveSwitchConfiguration()}>保存选中点位状态</button><button type="button" disabled={busy} onClick={()=>setBulkStateOpen(false)}>取消</button></section>}
      {bulkHistoryOpen&&<section className="pc-point-hint" aria-label="批量设置历史"><label>历史记录<select aria-label="批量历史记录状态" value={bulkHistoryEnabled?'enabled':'disabled'} disabled={busy} onChange={e=>setBulkHistoryEnabled(e.target.value==='enabled')}><option value="enabled">启用</option><option value="disabled">关闭</option></select></label><p>仅处理当前页勾选的 {unitSelection.length} 个点，其他点保持原状；已有点的历史策略会保留。启用时保留已有策略；新启用的状态量按值和质量变化记录，遥测及累计量按质量变化及 60 秒新观测记录。关闭不删除已有历史。</p><p>集控最多选择 10000 个留史点；可使用“留史点选择”跨页选点或添加画面上的点。请以已发布配置和历史查询为准。</p><p>逐点保存，遇到冲突或结果未知立即停止；请重新读取核对。</p><button type="button" disabled={!canEdit||!unitSelection.length} onClick={()=>void saveHistory()}>保存选中点位历史</button><button type="button" disabled={busy} onClick={()=>setBulkHistoryOpen(false)}>取消</button></section>}
      {visiblePoints.length ? <div className="eg-table-wrap"><table className="eg-data-table">
        <thead><tr><th scope="col"><input type="checkbox" aria-label="选择本页筛选点位" checked={visiblePoints.length>0&&visiblePoints.every(p=>unitSelection.includes(p.id))} disabled={!canEdit||!!editor||bulkOpen||bulkHistoryOpen||bulkStateOpen} onChange={e=>setUnitSelection(e.target.checked?visiblePoints.map(p=>p.id):[])}/></th><th scope="col">点名称</th><th scope="col">类型</th><th scope="col">采集地址</th><th scope="col">单位</th>{context.business==='central'&&<th scope="col">草稿历史策略</th>}<th scope="col">输入配置</th><th scope="col">操作</th></tr></thead>
        <tbody>{visiblePoints.map(value => {
          const inputs = inputsFor(value);
          const enabledInputs = inputs.filter(input => input.enabled).length;
          const addresses = inputs.map(input => `${input.channelId} / IOA ${input.ioa} / TI ${input.typeId} / ${input.enabled ? '配置启用' : '配置停用'}`).join('\n');
          const defaultEdit = value.id === tableSelectedId;
          return <tr key={value.id} className={selected === value.id ? 'selected' : ''}>
            <td><input type="checkbox" aria-label={`选择点位 ${value.name}`} checked={unitSelection.includes(value.id)} disabled={!canEdit||!!editor||bulkOpen||bulkHistoryOpen||bulkStateOpen} onChange={e=>setUnitSelection(ids=>e.target.checked?[...ids,value.id]:ids.filter(id=>id!==value.id))}/></td><td><button className="eg-row-link" type="button" disabled={!canEdit || !!editor || bulkOpen || bulkHistoryOpen || bulkStateOpen} onClick={()=>editPoint(value)} title={`逻辑点 ID：${value.id}`}>{value.name || value.id}</button></td>
            <td>{pointTypeLabel(value.type)}</td><td className="eg-mono" title={addresses}>{inputs.length === 1 ? <>{effectiveChannelId ? inputs[0].ioa : `${inputs[0].channelId} / ${inputs[0].ioa}`}<small>TI {inputs[0].typeId}</small></> : inputs.length ? <>{inputs.length} 项输入<small>{inputs.slice(0, 2).map(input => effectiveChannelId ? input.ioa : `${input.channelId} / ${input.ioa}`).join('、')}{inputs.length > 2 ? '…' : ''}</small></> : '无 IEC104 输入'}</td>
            <td>{value.unit || '—'}</td>{context.business==='central'&&<td>{value.historyPolicy?'已配置':'未配置'}</td>}<td>{inputs.length ? <Badge tone={enabledInputs ? 'blue' : 'neutral'}>{inputs.length === 1 ? enabledInputs ? '配置启用' : '配置停用' : `${enabledInputs}/${inputs.length} 项启用`}</Badge> : '—'}</td>
            <td><button className="eg-button" id={defaultEdit ? 'draft-point-edit' : undefined} type="button" aria-label={`编辑${value.name || value.id}`} disabled={!canEdit || !!editor || bulkOpen || bulkHistoryOpen || bulkStateOpen} onClick={()=>editPoint(value)}><Icon name="gear" size={16}/>编辑</button></td>
          </tr>;
        })}</tbody>
      </table></div> : <div className="eg-empty"><strong>{busy ? '正在读取点表' : page?.points.length ? '当前页没有匹配的点' : page ? '此范围本页没有点' : '点表尚未读取'}</strong><p>{page?.points.length ? '调整名称、地址或单位的搜索条件。' : page ? '点击“添加点”录入逻辑点；MMS 逻辑点可在工程总点表核对。' : '读取当前草稿后维护点表。'}</p></div>}
      <div className="eg-pane-footnote">
        <span>保存的配置，发布后生效。</span>
        {page?.afterPointId && <button className="eg-button" type="button" disabled={busy || !!editor || bulkHistoryOpen || bulkStateOpen} onClick={()=>load(false,true)}>返回第一页</button>}
        {page?.nextAfterPointId && <button className="eg-button" type="button" disabled={busy || !!editor || bulkHistoryOpen || bulkStateOpen} onClick={()=>load(true)}>下一页点位</button>}
        <p id="draft-point-message" hidden={!failure && !busy && !!page && (message === '本页点表已刷新。' || message.startsWith('已读取'))} className={failure ? 'eg-inline-alert' : 'eg-note'} role={failure ? 'alert' : 'status'} aria-live="polite">{failure ? message : busy ? '正在读取或保存…' : page ? message : ''}</p>
        <details><summary>输入绑定与高级协议说明</summary><p>按通道筛选包含禁用的 IEC104 输入引用；{effectiveChannelId ? '表格地址与启用摘要只显示当前通道。' : '工程总点表显示各点的全部 IEC104 输入。'}编辑保留逻辑点的全部输入和完整历史策略。MMS 绑定见高级运行模型。移除输入保留逻辑点与历史策略，保存不代表节点实际生效。</p></details>
      </div>
    </section>
    {editor && <Dialog title={editing ? `编辑点 · ${editor.name || editor.id}` : editor.sourceKind==='unbound'?'新建未绑定逻辑点':`添加点${effectiveChannelId ? ` · ${effectiveChannelId}` : ''}`} onClose={closeEditor} busy={busy} wide>
      <div className="eg-point-edit-dialog eg-point-editor-embedded">
        {failure && <p className="eg-inline-alert" role="alert">{message}</p>}
        {unknownView}
        {editorForm}
        <details className="eg-advanced eg-point-verification" open={verificationOpen} onToggle={event=>setVerificationOpen(event.currentTarget.open)}>
          <summary><Icon name="gear"/>高级版本核验<Icon name="down"/></summary>
          <div className="eg-advanced-body">
            <div className="eg-toolbar"><button className="eg-button" id="draft-point-dialog-check" type="button" disabled={!context.editable || busy} onClick={()=>load()}>读取最新点表</button><span className="eg-note">读取后核对最新定义，再继续保存。</span></div>
            {editing && latest && <details className="eg-advanced" open={newerPointVersion}><summary>查看最新点定义、全部输入与历史策略</summary><PointDetail centralHistory={context.business==='central'} point={latest}/></details>}
            {rebase}
          </div>
        </details>
      </div>
    </Dialog>}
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
    <div className="pc-point-actions"><button className="pc-point-button" id="draft-point-check" disabled={!context.editable || busy} onClick={()=>load()}>读取点表</button><button className="pc-point-button pc-point-primary" id="draft-point-new" disabled={!canEdit || !!editor || bulkOpen} onClick={addPoint}>新增逻辑点</button>{!effectiveChannelId&&<button className="pc-point-button" id="draft-point-new-unbound" disabled={!canEdit||!!editor} onClick={addUnboundPoint}>新建未绑定点</button>}</div>
    </div>
    <p id="draft-point-message" className={failure?'pc-point-error':'pc-point-hint'} role={failure?'alert':'status'} aria-live="polite">{message}</p>
    {page && <><PointList centralHistory={context.business==='central'} bindingsLabel="IEC104 输入" emptyBindingsText="无 IEC104 输入" points={page.points} selectedId={selected} onSelect={id=>{if(!busy)setSelected(id);}} emptyText={effectiveChannelId?'该通道没有 IEC104 逻辑点引用（含禁用绑定）；MMS 绑定见运行模型。':'当前草稿没有逻辑点，可新增 IEC104 或 IEC61850 输入点。'}/>{page.afterPointId && <button className="pc-point-button" disabled={busy || !!editor} onClick={()=>load(false,true)}>返回第一页</button>}{page.nextAfterPointId && <button className="pc-point-button" disabled={busy || !!editor} onClick={()=>load(true)}>下一页点位</button>}</>}
    {point && <PointDetail centralHistory={context.business==='central'} point={point} bindingsLabel="IEC104 输入"><button className="pc-point-button" id="draft-point-edit" disabled={!canEdit || !!editor || bulkOpen} onClick={()=>{setEditing(true);setEditor(clone(point));}}>编辑点位草稿</button></PointDetail>}
    {rebase}
    {unknownView}
    {editorForm}
    <CalculationEditor context={{...context, revisionId:effectiveRevisionId}}/>
  </div>;
}
