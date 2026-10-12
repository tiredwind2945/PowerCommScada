import React, {useEffect, useMemo, useRef, useState} from 'react';
import {BindingList, Iec104BindingFields} from '@powercomm/binding-ui/v1';
import {PointDetail} from '@powercomm/point-ui/v1';
import {createScadaBindingClient} from './scada-client.mjs';
import './scada.css';

const idPattern = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/;
const inputTypes = {single_point: [1, 2, 30], double_point: [3, 4, 31],
  analog: [9, 10, 11, 12, 13, 14, 21, 34, 35, 36]};
const rowId = binding => `${binding.pointId}/${binding.id}`;
const clone = value => structuredClone(value);
const initialBinding = (point, channelId) => ({id: '', pointId: point.id,
  direction: 'input', channelId, ioa: 0, typeId: inputTypes[point.type][0], enabled: false});

export function ScadaBindings({context, embedded = false, fixedChannelId, onEditorChange}) {
  const [revisionId, setRevisionId] = useState(context.revisionId || '');
  const [channelId, setChannelId] = useState('');
  const [page, setPage] = useState(null);
  const [offset, setOffset] = useState(0);
  const [selected, setSelected] = useState('');
  const [editor, setEditor] = useState(null);
  const [deletion, setDeletion] = useState(null);
  const [busy, setBusy] = useState(false);
  const [failure, setFailure] = useState(false);
  const [message, setMessage] = useState('读取草稿点表，按所属逻辑点维护 IEC104 输入绑定。');
  const sequence = useRef(0), controller = useRef(null), lastCursor = useRef('');
  const client = useMemo(() => createScadaBindingClient(context), [context.projectId, context.csrfToken]);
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
  useEffect(() => {editorChange.current?.(!!editor || !!deletion);}, [!!editor, !!deletion]);
  useEffect(() => {
    const next = {projectId: context.projectId, csrfToken: context.csrfToken, epoch: context.epoch,
      revisionId: context.revisionId || '', embedded, fixedChannelId};
    const previous = previousContext.current;
    const scopeChanged = !previous || Object.keys(next).some(key => next[key] !== previous[key]);
    previousContext.current = next;
    cancel(); setPage(null); setDeletion(null);
    if (scopeChanged) {
      lastCursor.current = ''; setRevisionId(next.revisionId); setChannelId('');
      setEditor(null); setSelected(''); setOffset(0);
    }
    if (embedded && idPattern.test(next.revisionId)) {
      // Keep a refreshed batch's complete owners available for explicit rebasing.
      void load(false, scopeChanged, true, next.revisionId, fixedChannelId ?? '');
    }
    return () => {sequence.current++; controller.current?.abort();};
  }, [context.projectId, context.csrfToken, context.epoch, context.revisionId,
    context.refreshVersion, context.editable, embedded, fixedChannelId]);
  const begin = () => {controller.current?.abort(); controller.current = new AbortController();
    setBusy(true); setFailure(false); return ++sequence.current;};
  function error(reason) {
    if (reason.status === 401) {context.onSessionExpired(); return;}
    setFailure(true);
    setMessage(reason.status === 409 ? '草稿或所属点已变化，编辑内容已保留。请重新读取，核对最新绑定后继续。'
      : reason.message || '请求结果未知，请重新读取绑定核验。');
  }
  async function load(more = false, first = false, automatic = false,
    requestedRevisionId = effectiveRevisionId, requestedChannelId = effectiveChannelId) {
    if ((!automatic && busy) || !context.editable) return;
    if (!idPattern.test(requestedRevisionId) || (requestedChannelId && !idPattern.test(requestedChannelId))) {
      setFailure(true); setMessage('请填写有效的草稿修订 ID 和可选通道 ID。'); return;
    }
    setDeletion(null);
    const requestScope = scope;
    const serial = begin();
    try {
      const afterPointId = first ? '' : more ? page.nextAfterPointId : page?.afterPointId || lastCursor.current;
      const result = await client.list(requestedRevisionId, {afterPointId, channelId: requestedChannelId}, controller.current.signal);
      if (serial !== sequence.current || requestScope !== activeScope.current) return;
      if (more && page.revisionRowVersion !== result.revisionRowVersion) {
        lastCursor.current = ''; throw new Error('草稿版本已变化，请重新读取第一批逻辑点。');
      }
      lastCursor.current = afterPointId; setPage({...result, afterPointId}); setOffset(0);
      setMessage(embedded ? `本批 ${result.points.length} 个逻辑点、${result.bindings.length} 项匹配输入。` : `已读取草稿版本 ${result.revisionRowVersion}，当前批次 ${result.points.length} 个逻辑点、${result.bindings.length} 项匹配输入。`);
    } catch (reason) {if (serial === sequence.current && requestScope === activeScope.current) {setPage(null); error(reason);}}
    finally {if (serial === sequence.current && requestScope === activeScope.current) setBusy(false);}
  }
  async function write(remove = false) {
    const draft = remove ? deletion : editor;
    if (!draft || busy || !page || !context.editable) return;
    const owner = page.points.find(point => point.id === draft.owner.id);
    if (!owner || owner.rowVersion !== draft.owner.rowVersion) return;
    const requestScope = scope;
    const serial = begin(); let committed = false;
    try {
      const stored = remove
        ? await client.remove(effectiveRevisionId, page.revisionRowVersion, draft.owner, draft.binding.id, controller.current.signal)
        : await client.save(effectiveRevisionId, page.revisionRowVersion, draft.owner, draft.binding, draft.originalId, controller.current.signal);
      if (serial !== sequence.current || requestScope !== activeScope.current) return;
      committed = true; setEditor(null); setDeletion(null); setPage(null);
      setSelected(remove ? '' : rowId(draft.binding)); context.onChanged(effectiveRevisionId);
      const result = await client.list(effectiveRevisionId, {afterPointId: page.afterPointId, channelId: effectiveChannelId}, controller.current.signal);
      if (serial !== sequence.current || requestScope !== activeScope.current) return;
      setPage({...result, afterPointId: page.afterPointId}); setOffset(0);
      setMessage(embedded ? `${remove ? '输入绑定已移除' : '输入绑定已保存'}，发布后生效。` : `${remove ? '输入绑定已移除' : '输入绑定草稿已保存'}，逻辑点 ${stored.id} 和历史策略保留。请重新生成工件并独立发布。`);
    } catch (reason) {
      if (serial === sequence.current && requestScope === activeScope.current) {
        if (reason.status !== 400) setPage(null);
        setDeletion(null);
        if (!committed && [0, 502, 503].includes(reason.status)) context.onChanged(effectiveRevisionId);
        if (committed && reason.status !== 401) {
          setFailure(true); setMessage('所属点已保存；绑定列表刷新失败，请重新读取核验。');
        } else error(reason);
      }
    } finally {if (serial === sequence.current && requestScope === activeScope.current) setBusy(false);}
  }
  const binding = page?.bindings.find(item => rowId(item) === selected);
  const owner = binding && page.points.find(point => point.id === binding.pointId);
  const latest = editor && page?.points.find(point => point.id === editor.owner.id);
  const editing = !!editor?.originalId;
  const compatibleOwners = page?.points.filter(point => inputTypes[point.type] && point.inputs.length < 16) || [];
  const canEdit = context.editable && !!page && !busy;
  const canSave = canEdit && !!latest && latest.rowVersion === editor?.owner.rowVersion;
  const scoped = change => {cancel(); lastCursor.current = ''; setPage(null); setSelected(''); setEditor(null); setDeletion(null); change();};
  const total = page?.bindings.length || 0;
  const rows = page?.bindings.slice(offset, offset + 25) || [];
  function rebase() {
    // Refresh the complete owner, so other bindings, metadata and policy survive a conflict.
    if (!latest || latest.type !== editor.owner.type) return;
    if (editing && latest.inputs.filter(input => input.bindingId === editor.originalId).length !== 1) {
      setFailure(true); setMessage('原绑定已被移除或重复，不能覆盖。请取消表单后核对。'); return;
    }
    setEditor({...editor, owner: clone(latest)});
  }
  return <div className="pc-binding-management">
    {!embedded && <p className="pc-binding-hint">已发布版本：{context.activeRevisionId || '尚未发布'} · 当前查看：草稿输入绑定</p>}
    <p className="pc-binding-hint">每批读取至多 50 个逻辑点，当前批次绑定每页显示 25 项。禁用仍保留通道引用；移除绑定保留逻辑点和历史策略。</p>
    <div className="pc-binding-fields">
      {!embedded && <label><span>草稿修订 ID</span><input id="draft-binding-revision" value={revisionId} disabled={!context.editable || busy} maxLength={64} onChange={event=>scoped(()=>setRevisionId(event.target.value))}/></label>}
      <label><span>{embedded ? '编辑版本' : '草稿版本'}</span><input id="draft-binding-version" readOnly value={page?.revisionRowVersion || ''}/></label>
      {!embedded && fixedChannelId === undefined && <label><span>按引用通道筛选（可空）</span><input id="draft-binding-channel-filter" value={channelId} disabled={!context.editable || busy || !!editor} maxLength={64} onChange={event=>scoped(()=>setChannelId(event.target.value))}/></label>}
    </div>
    <div className="pc-binding-actions"><button className="pc-binding-button" id="draft-binding-check" disabled={!context.editable || busy} onClick={()=>load()}>读取输入绑定</button><button className="pc-binding-button pc-binding-primary" id="draft-binding-new" disabled={!canEdit || !compatibleOwners.length || !!editor || !!deletion} onClick={()=>{const point=compatibleOwners[0];setEditor({owner:clone(point),binding:initialBinding(point,effectiveChannelId)});}}>向已有逻辑点添加输入</button></div>
    <p id="draft-binding-message" className={failure ? 'pc-binding-error' : 'pc-binding-hint'} role={failure ? 'alert' : 'status'} aria-live="polite">{message}</p>
    {page && <><BindingList bindings={rows} getRowId={rowId} selectedId={selected} onSelect={id=>{if(!busy && !editor){setSelected(id);setDeletion(null);}}} emptyText="当前批次没有匹配输入。可向现有逻辑点添加绑定，或读取下一批。"/>
      <div className="pc-binding-actions"><span className="pc-binding-hint">当前批次 {total} 项 · {total ? offset + 1 : 0}～{Math.min(offset + 25,total)}</span><button className="pc-binding-button" disabled={busy || !!editor || offset===0} onClick={()=>setOffset(Math.max(0,offset-25))}>上一页绑定</button><button className="pc-binding-button" disabled={busy || !!editor || offset+25>=total} onClick={()=>setOffset(offset+25)}>下一页绑定</button>{page.afterPointId && <button className="pc-binding-button" disabled={busy || !!editor} onClick={()=>load(false,true)}>返回第一批逻辑点</button>}{page.nextAfterPointId && <button className="pc-binding-button" disabled={busy || !!editor} onClick={()=>load(true)}>下一批逻辑点</button>}</div>
    </>}
    {binding && owner && <section className="pc-binding-detail" aria-label="输入绑定详情"><h3>输入绑定 {binding.id}</h3><p>逻辑点 {owner.name}（{owner.id}） · {binding.channelId} · IOA {binding.ioa} · TI {binding.typeId} · {binding.enabled ? '启用' : '禁用'}</p>
      <p className="pc-binding-hint">所属点版本 {owner.rowVersion}，其余 {owner.inputs.length-1} 项输入及完整历史策略会保留。</p>
      <div className="pc-binding-actions"><button className="pc-binding-button" id="draft-binding-edit" disabled={!canEdit || !!editor || !!deletion} onClick={()=>setEditor({owner:clone(owner),binding:clone(binding),originalId:binding.id})}>编辑输入绑定</button><button className="pc-binding-button" id="draft-binding-delete" disabled={!canEdit || !!editor || !!deletion} onClick={()=>setDeletion({owner:clone(owner),binding:clone(binding)})}>移除输入绑定</button></div>
      {deletion && <section aria-label="移除输入绑定确认"><p>确认从逻辑点 {deletion.owner.id} 移除 {deletion.binding.id}？移除只修改草稿。</p><button className="pc-binding-button" id="draft-binding-delete-confirm" disabled={!canEdit} onClick={()=>write(true)}>确认移除</button><button className="pc-binding-button" id="draft-binding-delete-cancel" disabled={busy} onClick={()=>setDeletion(null)}>取消</button></section>}
    </section>}
    {editor && <form className="pc-binding-editor" id="draft-binding-form" onSubmit={event=>{event.preventDefault();if(canSave)void write();}}><h3>{editing ? '编辑输入绑定' : '添加输入绑定'}</h3>
      <div className="pc-binding-fields"><label><span>所属逻辑点 · 稳定 ID</span><select id="draft-binding-point-select" disabled={busy || editing} value={editor.owner.id} onChange={event=>{const point=compatibleOwners.find(item=>item.id===event.target.value);setEditor({owner:clone(point),binding:initialBinding(point,effectiveChannelId)});}}>{(editing ? [editor.owner] : compatibleOwners).map(point=><option key={point.id} value={point.id}>{point.name}（{point.id}）</option>)}</select></label></div>
      <Iec104BindingFields value={editor.binding} onChange={value=>setEditor({...editor,binding:value})} disabled={busy} editing={editing} identityReadOnly={editing} showPoint={false} showDirection={false} typeIds={inputTypes[editor.owner.type] || []} maxLength={64} prefix="draft-binding"/>
      <p className="pc-binding-hint">{embedded ? '保存的配置，发布后生效。逻辑点与绑定 ID 保持不变。' : '通道 ID 由服务端按当前工程核验。地址改变保持逻辑点和绑定 ID；保存不会连接设备或改变已发布来源。'}</p>
      {latest && <details className="pc-binding-owner"><summary>查看最新所属点、全部输入和历史策略</summary><PointDetail point={latest}/></details>}
      {latest && latest.rowVersion !== editor.owner.rowVersion && <p className="pc-binding-hint">所属点版本已变化，请核对最新绑定与历史策略。<button className="pc-binding-button" id="draft-binding-rebase" type="button" disabled={busy || latest.type!==editor.owner.type} onClick={rebase}>以新版本继续编辑</button></p>}
      <div className="pc-binding-actions"><button className="pc-binding-button pc-binding-primary" id="draft-binding-save" type="submit" disabled={!canSave}>{busy?'正在保存…':embedded ? '保存' : '保存输入绑定草稿'}</button><button className="pc-binding-button" id="draft-binding-cancel" type="button" disabled={busy} onClick={()=>setEditor(null)}>取消</button></div>
    </form>}
  </div>;
}
