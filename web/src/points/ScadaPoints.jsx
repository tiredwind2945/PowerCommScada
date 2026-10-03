import React, {useEffect, useMemo, useRef, useState} from 'react';
import {PointList, PointDetail, PointEditor} from '@powercomm/point-ui/v1';
import {defaultPoint} from '@powercomm/point-ui/model';
import {createScadaPointClient} from './scada-client.mjs';
const idPattern = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/;
const clone = value => structuredClone(value);
export function ScadaPoints({context}) {
  const [revisionId, setRevisionId] = useState(context.revisionId || '');
  const [channelId, setChannelId] = useState('');
  const [page, setPage] = useState(null);
  const [selected, setSelected] = useState('');
  const [editor, setEditor] = useState(null);
  const [editing, setEditing] = useState(false);
  const [busy, setBusy] = useState(false);
  const [message, setMessage] = useState('填写草稿修订 ID，读取点表后可新增或编辑逻辑点。');
  const [failure, setFailure] = useState(false);
  const sequence = useRef(0), controller = useRef(null), lastCursor = useRef('');
  const client = useMemo(() => createScadaPointClient(context), [context.projectId, context.csrfToken]);
  function cancel() {sequence.current++; controller.current?.abort(); setBusy(false);}
  useEffect(() => () => {sequence.current++; controller.current?.abort();}, []);
  useEffect(() => {
    cancel(); lastCursor.current = ''; setRevisionId(context.revisionId || '');
    setPage(null); setEditor(null); setSelected(''); setChannelId('');
  }, [context.revisionId]);
  useEffect(() => {cancel(); setPage(null);}, [context.refreshVersion]);
  function begin() {controller.current?.abort(); controller.current = new AbortController(); setBusy(true); setFailure(false); return ++sequence.current;}
  function error(reason) {
    if (reason.status === 401) {context.onSessionExpired(); return;}
    setFailure(true);
    setMessage(reason.status === 409 ? '草稿或点位已被修改，编辑内容已保留。请重新读取并核对后再保存。' : reason.message || '结果未知，请重新读取点表核验。');
  }
  async function load(more = false, first = false) {
    if (!context.editable || busy) return;
    if (!idPattern.test(revisionId) || (channelId && !idPattern.test(channelId))) {
      setFailure(true); setMessage('请填写有效的草稿修订 ID 和可选通道 ID。'); return;
    }
    const serial = begin();
    try {
      const afterPointId = first ? '' : more ? page.nextAfterPointId : page?.afterPointId || lastCursor.current;
      const result = await client.list(revisionId, {afterPointId, channelId}, controller.current.signal);
      if (serial !== sequence.current) return;
      if (more && result.revisionRowVersion !== page.revisionRowVersion) {
        lastCursor.current = ''; setPage(null); throw new Error('草稿版本已变化，请重新读取第一页。');
      }
      lastCursor.current = afterPointId; setPage({...result, afterPointId});
      setMessage(`已读取草稿版本 ${result.revisionRowVersion}。输入绑定和历史策略在发布后才生效。`);
    } catch (reason) {if (serial === sequence.current) {setPage(null); error(reason);}}
    finally {if (serial === sequence.current) setBusy(false);}
  }
  async function save(point) {
    if (!page || busy || !context.editable) return;
    const afterPointId = editing ? page.afterPointId || '' : '';
    const serial = begin(); let committed = false;
    try {
      const stored = await client.save(revisionId, page.revisionRowVersion, point, editing, controller.current.signal);
      if (serial !== sequence.current) return;
      committed = true; setEditor(null); setSelected(stored.id); setPage(null); context.onChanged(revisionId);
      const result = await client.list(revisionId, {afterPointId, channelId}, controller.current.signal);
      if (serial !== sequence.current) return;
      lastCursor.current = afterPointId; setPage({...result, afterPointId});
      setMessage(`逻辑点 ${stored.id} 草稿已保存。移除输入不会删除逻辑点；请重新生成或上传工件并独立发布。`);
    } catch (reason) {
      if (serial === sequence.current) {
        setPage(null);
        if (!committed && [0, 502, 503].includes(reason.status)) context.onChanged(revisionId);
        if (committed && reason.status !== 401) {
          setFailure(true); setMessage(`逻辑点 ${point.id} 已保存；列表刷新失败，请重新读取。`);
        } else error(reason);
      }
    } finally {if (serial === sequence.current) setBusy(false);}
  }
  const point = page?.points.find(item => item.id === selected);
  const latest = editor && page?.points.find(item => item.id === editor.id);
  const canEdit = context.editable && !!page && !busy;
  const changeScope = change => {cancel(); lastCursor.current = ''; setPage(null); change();};
  return <div className="pc-point-management">
    <p className="pc-point-hint">工程已发布版本：{context.activeRevisionId || '尚未发布'} · 当前查看：草稿</p>
    <p className="pc-point-hint">本页输入列和通道筛选仅表示 IEC104 输入；MMS 绑定见高级运行模型。逻辑点 ID 与协议地址分别保存；移除 IEC104 输入后，逻辑点及历史策略保留。</p>
    <div className="pc-point-fields">
      <label htmlFor="draft-point-revision"><span>草稿修订 ID</span><input id="draft-point-revision" value={revisionId} disabled={!context.editable || busy} maxLength={64} onChange={event=>changeScope(()=>{setRevisionId(event.target.value);setEditor(null);setSelected('');})}/></label>
      <label htmlFor="draft-point-version"><span>草稿版本</span><input id="draft-point-version" readOnly value={page?.revisionRowVersion || ''}/></label>
      <label htmlFor="draft-point-channel-filter"><span>按 IEC104 引用通道筛选（可空）</span><input id="draft-point-channel-filter" value={channelId} disabled={!context.editable || busy} maxLength={64} onChange={event=>changeScope(()=>setChannelId(event.target.value))}/></label>
    </div>
    <div className="pc-point-actions"><button className="pc-point-button" id="draft-point-check" disabled={!context.editable || busy} onClick={()=>load()}>读取点表</button><button className="pc-point-button pc-point-primary" id="draft-point-new" disabled={!canEdit || !!editor} onClick={()=>{const point=defaultPoint();if(channelId)point.inputs[0].channelId=channelId;setEditing(false);setEditor(point);}}>新增逻辑点</button></div>
    <p id="draft-point-message" className={failure?'pc-point-error':'pc-point-hint'} role={failure?'alert':'status'} aria-live="polite">{message}</p>
    {page && <><PointList bindingsLabel="IEC104 输入" emptyBindingsText="无 IEC104 输入" points={page.points} selectedId={selected} onSelect={id=>{if(!busy)setSelected(id);}} emptyText={channelId?'该通道没有 IEC104 逻辑点引用（含禁用绑定）；MMS 绑定见运行模型。':'当前草稿没有逻辑点，可新增 IEC104 或 IEC61850 输入点。'}/>{page.afterPointId && <button className="pc-point-button" disabled={busy || !!editor} onClick={()=>load(false,true)}>返回第一页</button>}{page.nextAfterPointId && <button className="pc-point-button" disabled={busy || !!editor} onClick={()=>load(true)}>下一页点位</button>}</>}
    {point && <PointDetail point={point} bindingsLabel="IEC104 输入"><button className="pc-point-button" id="draft-point-edit" disabled={!canEdit || !!editor} onClick={()=>{setEditing(true);setEditor(clone(point));}}>编辑点位草稿</button></PointDetail>}
    {editor && editing && latest && latest.rowVersion !== editor.rowVersion && <p className="pc-point-hint">已读取新点位版本，请核对最新详情中的绑定和历史策略。<button className="pc-point-button" id="draft-point-rebase" disabled={busy || latest.type !== editor.type} onClick={()=>{setSelected(editor.id);setEditor({...editor,rowVersion:latest.rowVersion});}}>以新版本继续编辑</button></p>}
    {editor && <PointEditor value={editor} onChange={setEditor} onSave={save} onCancel={()=>setEditor(null)} busy={busy} editing={editing} allowEmptyInputs={editing || editor.inputProtocol === 'iec61850'} typeOptions={editor.inputProtocol === 'iec61850' ? [{value:'single_point',label:'单点状态'},{value:'analog',label:'模拟量'}] : undefined} inputProtocolOptions={[{value:'iec104',label:'IEC104'},{value:'iec61850',label:'IEC61850 MMS（高级模型）'}]} canSave={canEdit && (!editing || (latest?.rowVersion === editor.rowVersion && latest?.type === editor.type))}/>}
  </div>;
}
