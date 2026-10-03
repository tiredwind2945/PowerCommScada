import React, {useEffect, useMemo, useRef, useState} from 'react';
import {ChannelList, ChannelDetail, ChannelEditor} from '@powercomm/channel-ui/v1';
import {defaultClientSettings} from '@powercomm/channel-ui/model';
import {createScadaChannelClient} from './scada-client.mjs';

export function ScadaChannels({context}) {
  const [revisionId, setRevisionId] = useState(context.revisionId || '');
  const [page, setPage] = useState(null);
  const [selected, setSelected] = useState('');
  const [editor, setEditor] = useState(null);
  const [editing, setEditing] = useState(false);
  const [deletion, setDeletion] = useState(null);
  const [busy, setBusy] = useState(false);
  const [message, setMessage] = useState('请选择工程并填写草稿修订 ID，读取通道。');
  const [failure, setFailure] = useState(false);
  const sequence = useRef(0);
  const controller = useRef(null);
  const lastCursor = useRef('');
  const client = useMemo(() => createScadaChannelClient(context), [context.projectId, context.csrfToken]);
  const cancel = () => {sequence.current++; controller.current?.abort(); setBusy(false);};
  useEffect(() => () => {sequence.current++; controller.current?.abort();}, []);
  useEffect(() => {
    cancel(); lastCursor.current = ''; setRevisionId(context.revisionId || ''); setPage(null); setEditor(null); setSelected(''); setDeletion(null);
  }, [context.revisionId]);
  useEffect(() => {
    // Another draft editor invalidates our CAS baseline, but preserves unsaved fields.
    cancel(); setPage(null); setDeletion(null);
  }, [context.refreshVersion]);
  function begin() {controller.current?.abort(); controller.current = new AbortController(); setBusy(true); setFailure(false); return ++sequence.current;}
  function error(error) {
    if (error.status === 401) {context.onSessionExpired(); return;}
    setFailure(true);
    setMessage(error.code === 'DRAFT_CHANNEL_REFERENCED' ? error.message : error.status === 409 ? '草稿或通道已被修改。请重新读取后核对，再保存或确认删除。' : error.message || '请求结果未知，请重新读取通道核验。');
  }
  async function load(more = false, first = false) {
    setDeletion(null);
    if (!/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(revisionId)) {setFailure(true);setMessage('请填写有效的草稿修订 ID。');return;}
    const serial = begin();
    try {
      const afterChannelId = first ? '' : more ? page.nextAfterChannelId : page?.afterChannelId || lastCursor.current;
      const result = await client.list(revisionId, afterChannelId, controller.current.signal);
      if (serial !== sequence.current) return;
      if (more && result.revisionRowVersion !== page.revisionRowVersion) {setPage(null);throw new Error('草稿版本已变化，请重新读取第一页。');}
      lastCursor.current = afterChannelId;
      setPage({...result, afterChannelId});
      setMessage(`已读取草稿版本 ${result.revisionRowVersion}。草稿保存不改变运行配置。`);
    } catch (reason) {if (serial === sequence.current) {setPage(null);error(reason);}}
    finally {if (serial === sequence.current) setBusy(false);}
  }
  async function remove() {
    if (!page || busy || !context.editable || !deletion ||
        page.revisionRowVersion !== deletion.revisionRowVersion) return;
    const target = deletion.channel;
    const serial = begin();
    let committed = false;
    try {
      await client.remove(revisionId, deletion.revisionRowVersion, target, controller.current.signal);
      if (serial !== sequence.current) return;
      committed = true;
      setDeletion(null); setSelected(''); setPage(null); context.onChanged(revisionId);
      // Reload the first page so removing the last row of a page never leaves a stranded cursor.
      lastCursor.current = '';
      const fresh = await client.list(revisionId, '', controller.current.signal);
      if (serial !== sequence.current) return;
      setPage({...fresh, afterChannelId: ''});
      setMessage(`通道 ${target.id} 已从草稿删除。运行配置在独立发布后才会改变。`);
    } catch (reason) {
      if (serial === sequence.current) {
        setDeletion(null);
        if (reason.code !== 'DRAFT_CHANNEL_REFERENCED') setPage(null);
        if (!committed && [0, 502, 503].includes(reason.status)) context.onChanged(revisionId);
        if (committed && reason.status !== 401) {
          setFailure(true); setMessage(`通道 ${target.id} 已从草稿删除；列表刷新失败，请重新读取。`);
        } else error(reason);
      }
    } finally {if (serial === sequence.current) setBusy(false);}
  }
  async function save(value) {
    if (!page || busy) return;
    const afterChannelId = editing ? page.afterChannelId || '' : '';
    const serial = begin();
    try {
      const result = await client.save(revisionId, page.revisionRowVersion, value, editing, controller.current.signal);
      if (serial !== sequence.current) return;
      setEditor(null); setSelected(result.id); setPage(null); context.onChanged(revisionId);
      const fresh = await client.list(revisionId, afterChannelId, controller.current.signal);
      if (serial !== sequence.current) return;
      lastCursor.current = afterChannelId; setPage({...fresh,afterChannelId}); setMessage(`通道 ${result.id} 草稿已保存。须生成工件并独立发布后才能生效。`);
    } catch (reason) {if (serial === sequence.current) {setPage(null);error(reason);}}
    finally {if (serial === sequence.current) setBusy(false);}
  }
  const channel = page?.channels.find(item => item.id === selected);
  const canEdit = context.editable && !!page && !busy;
  return <div className="pc-channel-management">
    <p className="pc-channel-hint">工程配置统一由 SCADA 保存。草稿、已发布版本和节点实际生效版本须分别核验。</p>
    <p className="pc-channel-hint">工程已发布版本：{context.activeRevisionId || '尚未发布'} · 当前查看：草稿</p>
    <div className="pc-channel-fields">
      <label htmlFor="draft-channel-revision"><span>草稿修订 ID</span><input id="draft-channel-revision" value={revisionId} disabled={!context.editable || busy} maxLength={64} onChange={event=>{cancel();lastCursor.current='';setRevisionId(event.target.value);setPage(null);setEditor(null);setSelected('');setDeletion(null);}}/></label>
      <label htmlFor="draft-channel-version"><span>草稿版本</span><input id="draft-channel-version" readOnly value={page?.revisionRowVersion || ''}/></label>
    </div>
    <div className="pc-channel-actions"><button className="pc-channel-button" id="draft-channel-check" disabled={!context.editable || busy} onClick={()=>load()}>读取通道列表</button><button className="pc-channel-button pc-primary" id="draft-channel-new" disabled={!canEdit || !!editor || !!deletion} onClick={()=>{setEditing(false);setEditor({id:'',nodeId:'',protocol:'iec104',enabled:false,settings:defaultClientSettings()});}}>新建采集通道</button></div>
    <p id="draft-channel-message" className={failure?'pc-channel-error':'pc-channel-hint'} role={failure?'alert':'status'} aria-live="polite">{message}</p>
    {page && <><ChannelList channels={page.channels} selectedId={selected} onSelect={id=>{if(!busy){setSelected(id);setDeletion(null);}}} emptyText="当前草稿没有通道，可新建 IEC104 或 IEC61850 采集通道。"/>{page.afterChannelId && <button className="pc-channel-button" disabled={busy || !!editor} onClick={()=>load(false,true)}>返回首屏</button>}{page.nextAfterChannelId && <button className="pc-channel-button" disabled={busy || !!editor} onClick={()=>load(true)}>下一页通道</button>}</>}
    {channel && <ChannelDetail channel={channel}><button className="pc-channel-button" id="draft-channel-edit" disabled={!canEdit || !!editor || !!deletion || !['iec104','iec61850'].includes(channel.protocol) || channel.roleLabel !== '采集'} onClick={()=>{setEditing(true);setEditor({...channel,settings:{...channel.settings}});}}>编辑参数草稿</button><button className="pc-channel-button" id="draft-channel-delete" disabled={!canEdit || !!editor || !!deletion} onClick={()=>setDeletion({channel,revisionRowVersion:page.revisionRowVersion})}>删除草稿通道</button>{channel.protocol === 'iec61850' && <p>连接参数、SCL 资源与 MMS 输入绑定请在高级运行模型工件中核验。</p>}
      {deletion && <section aria-label="删除草稿通道确认" className="pc-channel-section">
        <h3>确认从草稿删除 {deletion.channel.id}？</h3>
        <p className="pc-channel-hint">当前草稿版本 {deletion.revisionRowVersion}，通道版本 {deletion.channel.rowVersion}。被逻辑点引用的通道不能删除；请先移除输入绑定（含禁用绑定）。</p>
        <p className="pc-channel-hint">删除只修改草稿，正式发布后才影响运行。</p>
        <div className="pc-channel-actions"><button className="pc-channel-button" id="draft-channel-delete-confirm" disabled={busy || !canEdit} onClick={remove}>{busy?'正在删除…':'确认删除'}</button><button className="pc-channel-button" id="draft-channel-delete-cancel" disabled={busy} onClick={()=>setDeletion(null)}>取消</button></div>
      </section>}
    </ChannelDetail>}
    {editor && editing && page && page.channels.some(item=>item.id === editor.id && item.rowVersion !== editor.rowVersion) && <p className="pc-channel-hint">已读取新的通道版本，请先核对详情中的最新参数。<button className="pc-channel-button" onClick={()=>{setSelected(editor.id);setEditor({...editor,rowVersion:page.channels.find(item=>item.id === editor.id).rowVersion});}}>以新版本继续编辑</button></p>}
    {editor && <ChannelEditor value={editor} onChange={setEditor} onSave={save} onCancel={()=>setEditor(null)} busy={busy} canSave={!!page && (!editing || page.channels.some(item=>item.id === editor.id && item.rowVersion === editor.rowVersion))} editing={editing} protocolOptions={[{value:'iec104',label:'IEC104'},{value:'iec61850',label:'IEC61850 MMS（高级模型）'}]}/>}
  </div>;
}
