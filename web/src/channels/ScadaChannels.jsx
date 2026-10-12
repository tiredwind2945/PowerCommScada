import React, {useEffect, useMemo, useRef, useState} from 'react';
import {ChannelList, ChannelDetail, ChannelEditor} from '@powercomm/channel-ui/v1';
import {defaultClientSettings, endpointOf} from '@powercomm/channel-ui/model';
import {createScadaChannelClient} from './scada-client.mjs';
import {Badge, Dialog, EmptyState, Icon} from '../common/engineering-ui.jsx';
import {AcquisitionConnection} from '../engineering/AcquisitionConnection.jsx';

const matchingChannels = (channels, search, enabledFilter) => channels.filter(item =>
  item.roleLabel === '采集'
  && `${item.id} ${item.nodeId} ${item.protocol} ${endpointOf(item.settings)}`.toLowerCase().includes(search.trim().toLowerCase())
  && (enabledFilter === 'all' || Boolean(item.enabled) === (enabledFilter === 'enabled')));
const protocolLabel = protocol => ({iec104: 'IEC104', iec61850: 'IEC61850 MMS'}[protocol] || protocol || '—');

export function ScadaChannels({context, acquisition = false, scopeLocked = false, onSelectChannel, onEditorChange, renderDevicePoints}) {
  const [revisionId, setRevisionId] = useState(context.revisionId || '');
  const [page, setPage] = useState(null);
  const [selected, setSelected] = useState('');
  const [editor, setEditor] = useState(null);
  const [editing, setEditing] = useState(false);
  const [deletion, setDeletion] = useState(null);
  const [busy, setBusy] = useState(false);
  const [message, setMessage] = useState('请选择工程并填写草稿修订 ID，读取通道。');
  const [failure, setFailure] = useState(false);
  const [search, setSearch] = useState('');
  const [enabledFilter, setEnabledFilter] = useState('all');
  const sequence = useRef(0);
  const controller = useRef(null);
  const lastCursor = useRef('');
  const selectionState = useRef(null);
  selectionState.current = {selected, editor, deletion, scopeLocked, search, enabledFilter};
  const client = useMemo(() => createScadaChannelClient(context), [context.projectId, context.csrfToken]);
  const cancel = () => {sequence.current++; controller.current?.abort(); setBusy(false);};
  useEffect(() => () => {sequence.current++; controller.current?.abort();}, []);
  useEffect(() => {onEditorChange?.(!!editor || !!deletion);}, [!!editor, !!deletion, onEditorChange]);
  useEffect(() => {
    cancel(); lastCursor.current = ''; setRevisionId(context.revisionId || ''); setPage(null); setEditor(null); setSelected(''); setDeletion(null);
  }, [context.revisionId]);
  useEffect(() => {
    // Another draft editor invalidates our CAS baseline, but preserves unsaved fields.
    cancel(); setPage(null); setDeletion(null);
  }, [context.refreshVersion]);
  useEffect(() => {
    if (acquisition && context.editable && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(revisionId)) void load();
  }, [acquisition, revisionId, context.refreshVersion, context.editable]);
  function begin() {controller.current?.abort(); controller.current = new AbortController(); setBusy(true); setFailure(false); return ++sequence.current;}
  function selectChannel(id) {
    if (busy || editor || scopeLocked) return;
    setSelected(id); setDeletion(null); onSelectChannel?.(id);
  }
  function changeFilters(nextSearch, nextEnabledFilter) {
    setSearch(nextSearch); setEnabledFilter(nextEnabledFilter);
    if (busy || editor || deletion || scopeLocked || !page) return;
    const matches = matchingChannels(page.channels, nextSearch, nextEnabledFilter);
    if (!matches.some(item => item.id === selected)) selectChannel(matches[0]?.id || '');
  }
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
      const selection = selectionState.current;
      const matches = matchingChannels(result.channels, selection.search, selection.enabledFilter);
      if (acquisition && !selection.editor && !selection.deletion && !selection.scopeLocked && !matches.some(item => item.id === selection.selected)) {
        const id = matches[0]?.id || '';
        setSelected(id); onSelectChannel?.(id);
      }
      setMessage(acquisition ? '本页设备列表已刷新。' : `已读取草稿版本 ${result.revisionRowVersion}。草稿保存不改变运行配置。`);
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
      setDeletion(null); setSelected(''); onSelectChannel?.(''); setPage(null); context.onChanged(revisionId);
      // Reload the first page so removing the last row of a page never leaves a stranded cursor.
      lastCursor.current = '';
      const fresh = await client.list(revisionId, '', controller.current.signal);
      if (serial !== sequence.current) return;
      setPage({...fresh, afterChannelId: ''});
      if (acquisition) {
        const selection = selectionState.current;
        const id = matchingChannels(fresh.channels, selection.search, selection.enabledFilter)[0]?.id || '';
        setSelected(id); onSelectChannel?.(id);
      }
      setMessage(acquisition ? `采集设备 ${target.id} 已删除。` : `通道 ${target.id} 已从草稿删除。运行配置在独立发布后才会改变。`);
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
    if (!page || busy || !context.editable || scopeLocked) return;
    const afterChannelId = editing ? page.afterChannelId || '' : '';
    const serial = begin();
    let committed = false;
    try {
      const result = await client.save(revisionId, page.revisionRowVersion, value, editing, controller.current.signal);
      if (serial !== sequence.current) return;
      committed = true;
      setEditor(null); setSelected(result.id); onSelectChannel?.(result.id); setSearch(''); setEnabledFilter('all'); setPage(null); context.onChanged(revisionId);
      const fresh = await client.list(revisionId, afterChannelId, controller.current.signal);
      if (serial !== sequence.current) return;
      lastCursor.current = afterChannelId; setPage({...fresh,afterChannelId}); setMessage(acquisition ? `采集设备 ${result.id} 已保存。` : `通道 ${result.id} 草稿已保存。须生成工件并独立发布后才能生效。`);
    } catch (reason) {if (serial === sequence.current) {
      setPage(null);
      if (!committed && [0, 502, 503].includes(reason.status)) context.onChanged(revisionId);
      if (committed && reason.status !== 401) {setFailure(true);setMessage(`通道 ${value.id} 草稿已保存；列表刷新失败，请重新读取。`);}
      else error(reason);
    }}
    finally {if (serial === sequence.current) setBusy(false);}
  }
  const channel = page?.channels.find(item => item.id === selected);
  const canEdit = context.editable && !!page && !busy;
  const details = <>
    {channel && (!acquisition || !editor || (editing && channel.rowVersion !== editor.rowVersion)) && <ChannelDetail channel={channel}><button className="pc-channel-button" id="draft-channel-edit" disabled={!canEdit || !!editor || !!deletion || scopeLocked || !['iec104','iec61850'].includes(channel.protocol) || channel.roleLabel !== '采集'} onClick={()=>{setEditing(true);setEditor({...channel,settings:{...channel.settings}});}}>编辑连接参数</button><button className="pc-channel-button" id="draft-channel-delete" disabled={!canEdit || !!editor || !!deletion || scopeLocked} onClick={()=>setDeletion({channel,revisionRowVersion:page.revisionRowVersion})}>删除草稿通道</button>{channel.protocol === 'iec61850' && <p>连接参数、SCL 资源与 MMS 输入绑定请在高级运行模型工件中核验。</p>}
      {deletion && <section aria-label="删除草稿通道确认" className="pc-channel-section">
        <h3>确认从草稿删除 {deletion.channel.id}？</h3>
        <p className="pc-channel-hint">当前草稿版本 {deletion.revisionRowVersion}，通道版本 {deletion.channel.rowVersion}。被逻辑点引用的通道不能删除；请先移除输入绑定（含禁用绑定）。</p>
        <p className="pc-channel-hint">删除只修改草稿，正式发布后才影响运行。</p>
        <div className="pc-channel-actions"><button className="pc-channel-button" id="draft-channel-delete-confirm" disabled={busy || !canEdit} onClick={remove}>{busy?'正在删除…':'确认删除'}</button><button className="pc-channel-button" id="draft-channel-delete-cancel" disabled={busy} onClick={()=>setDeletion(null)}>取消</button></div>
      </section>}
    </ChannelDetail>}
    {editor && editing && page && page.channels.some(item=>item.id === editor.id && item.rowVersion !== editor.rowVersion) && <p className="pc-channel-hint">已读取新的通道版本，请先核对详情中的最新参数。<button className="pc-channel-button" onClick={()=>{setSelected(editor.id);setEditor({...editor,rowVersion:page.channels.find(item=>item.id === editor.id).rowVersion});}}>以新版本继续编辑</button></p>}
    {editor && <ChannelEditor compact={acquisition} value={editor} onChange={setEditor} onSave={save} onCancel={()=>setEditor(null)} busy={busy} canSave={canEdit && !scopeLocked && (!editing || page.channels.some(item=>item.id === editor.id && item.rowVersion === editor.rowVersion))} editing={editing} protocolOptions={[{value:'iec104',label:'IEC104'},{value:'iec61850',label:'IEC61850 MMS（高级模型）'}]}/>}
  </>;
  const acquisitionChannels = page?.channels.filter(item => item.roleLabel === '采集') || [];
  const visibleChannels = matchingChannels(page?.channels || [], search, enabledFilter);
  if (acquisition) return <div className="eg-config-workspace">
    <input type="hidden" id="draft-channel-revision" value={revisionId} readOnly/>
    <input type="hidden" id="draft-channel-version" value={page?.revisionRowVersion || ''} readOnly/>
    <section className="eg-config-list" aria-label="采集设备列表">
      <div className="eg-config-list-heading"><h2>采集设备</h2><span>{page ? `本页 ${acquisitionChannels.length} 台` : '待读取'}</span>
        <button className="eg-icon-button" type="button" id="draft-channel-check" aria-label="重新读取采集设备列表" title="重新读取设备"
          disabled={!context.editable || busy || !revisionId} onClick={()=>load()}><Icon name="refresh"/></button>
      </div>
      <div className="eg-toolbar eg-config-list-toolbar">
        <label className="eg-search"><Icon name="search"/><input type="search" value={search} aria-label="搜索当前页采集设备" placeholder="搜索设备或地址"
          disabled={busy || !!editor || !!deletion || scopeLocked} onChange={event=>changeFilters(event.target.value, enabledFilter)}/></label>
        <div className="eg-toolbar-group">
          <select className="eg-filter-select" value={enabledFilter} aria-label="筛选设备配置启用状态" disabled={busy || !!editor || !!deletion || scopeLocked}
            onChange={event=>changeFilters(search, event.target.value)}><option value="all">全部设备</option><option value="enabled">配置启用</option><option value="disabled">配置停用</option></select>
          <button className="eg-button eg-button-primary" type="button" id="draft-channel-new" disabled={!canEdit || !!editor || !!deletion || scopeLocked}
            onClick={()=>{setEditing(false);setEditor({id:'',nodeId:'',protocol:'iec104',enabled:false,settings:defaultClientSettings()});}}><Icon name="plus"/>添加设备</button>
        </div>
      </div>
      <div className="eg-config-object-list">
        {visibleChannels.map(item=><button key={item.id} type="button" className={`eg-config-object-card ${selected === item.id ? 'is-selected' : ''}`}
          aria-current={selected === item.id ? 'true' : undefined} disabled={busy || !!editor || !!deletion || scopeLocked} onClick={()=>selectChannel(item.id)}>
          <span className="eg-config-object-heading"><strong>{item.id}</strong><Badge tone={item.enabled ? 'blue' : 'neutral'}>{item.enabled ? '配置启用' : '配置停用'}</Badge></span>
          <span className="eg-config-object-copy"><span>{protocolLabel(item.protocol)}</span><span className="eg-mono">{item.protocol === 'iec61850' ? '高级运行模型配置' : endpointOf(item.settings)}</span></span>
          <span className="eg-config-object-footer"><span>节点 {item.nodeId || '未指定'}</span><Icon name="chevron" size={16}/></span>
        </button>)}
        {!visibleChannels.length && <EmptyState title={!revisionId ? '尚未开始编辑' : !page ? '设备列表待读取' : acquisitionChannels.length ? '没有匹配的设备' : '本页暂无采集设备'}>
          {!revisionId ? '准备编辑版本后，可添加设备和点表。' : !page ? '读取设备列表后维护配置。' : acquisitionChannels.length ? '调整名称、地址或配置状态筛选。' : '添加采集设备，或查看下一页通道。'}
        </EmptyState>}
      </div>
      {(page?.afterChannelId || page?.nextAfterChannelId) && <div className="eg-toolbar eg-channel-pagination">
        {page.afterChannelId && <button className="eg-button" type="button" disabled={busy || !!editor || !!deletion || scopeLocked} onClick={()=>load(false,true)}>返回第一页</button>}
        {page.nextAfterChannelId && <button className="eg-button" type="button" disabled={busy || !!editor || !!deletion || scopeLocked} onClick={()=>load(true)}>下一页设备</button>}
      </div>}
      <p id="draft-channel-message" hidden={!failure && !busy && (!revisionId || (!!page && (message === '本页设备列表已刷新。' || message.startsWith('已读取'))))} className={failure ? 'eg-form-hint eg-inline-error' : 'eg-form-hint'} role={failure ? 'alert' : 'status'} aria-live="polite">{failure ? message : busy ? '正在读取或保存…' : message}</p>
      <p className="eg-form-hint">配置状态不代表现场连接状态</p>
    </section>
    <div className="eg-config-workbench">
      <section className="eg-config-settings" aria-label="设备连接">
        <div className="eg-editor-heading eg-connection-heading"><h2>设备连接</h2>
          {channel && !editor && <div className="eg-connection-tools">
            <label className="eg-connection-enabled"><input type="checkbox" checked={Boolean(channel.enabled)} disabled aria-label="设备配置启用状态"/><span>配置启用</span></label>
            <div className="eg-editor-tools">
              <button className="eg-icon-button" type="button" id="draft-channel-edit" aria-label="编辑设备连接参数" title="编辑连接参数"
                disabled={!canEdit || !!deletion || scopeLocked || !['iec104','iec61850'].includes(channel.protocol) || channel.roleLabel !== '采集'}
                onClick={()=>{setEditing(true);setEditor({...channel,settings:{...channel.settings}});}}><Icon name="gear"/></button>
              <button className="eg-icon-button" type="button" id="draft-channel-delete" aria-label="删除选中的采集设备" title="删除采集设备"
                disabled={!canEdit || !!deletion || scopeLocked} onClick={()=>setDeletion({channel,revisionRowVersion:page.revisionRowVersion})}><Icon name="trash"/></button>
            </div>
          </div>}
        </div>
        {channel && (!editor || (editing && channel.rowVersion !== editor.rowVersion)) && <AcquisitionConnection channel={channel}/>}
        {editor && editing && page && page.channels.some(item=>item.id === editor.id && item.rowVersion !== editor.rowVersion) && <p className="eg-inline-alert">已读取新的通道版本，请先核对上方最新参数。<button className="eg-text-button" type="button" disabled={busy} onClick={()=>{setSelected(editor.id);setEditor({...editor,rowVersion:page.channels.find(item=>item.id === editor.id).rowVersion});}}>以新版本继续编辑</button></p>}
        {editor && <div className="eg-acquisition-editor"><ChannelEditor compact value={editor} onChange={setEditor} onSave={save} onCancel={()=>setEditor(null)} busy={busy} saveLabel="保存" hint="保存的配置，发布后生效。连接参数变化可能导致设备重连。"
          canSave={canEdit && !scopeLocked && (!editing || page.channels.some(item=>item.id === editor.id && item.rowVersion === editor.rowVersion))} editing={editing}
          protocolOptions={[{value:'iec104',label:'IEC104'},{value:'iec61850',label:'IEC61850 MMS（高级模型）'}]}/></div>}
        {!channel && !editor && <EmptyState title={revisionId ? '选择一台设备' : '开始编辑配置'}>{revisionId ? '从左侧选择采集设备，查看连接参数和所属点表。' : '点击开始编辑，系统会准备编辑版本'}</EmptyState>}
      </section>
      {renderDevicePoints?.(selected, channel)}
    </div>
    {deletion && <Dialog title={`删除采集设备 · ${deletion.channel.id}`} busy={busy} onClose={()=>{if (!busy) setDeletion(null);}} footer={<>
      <button className="eg-button" type="button" id="draft-channel-delete-cancel" disabled={busy} onClick={()=>setDeletion(null)}>取消</button>
      <button className="eg-button danger" type="button" id="draft-channel-delete-confirm" disabled={busy || !canEdit || scopeLocked} onClick={remove}>{busy ? '正在删除…' : '确认删除'}</button>
    </>}><p>从草稿删除采集设备“{deletion.channel.id}”？</p><p className="eg-editor-note">当前草稿版本 {deletion.revisionRowVersion}，设备版本 {deletion.channel.rowVersion}。被逻辑点引用的设备不能删除；请先移除输入绑定（含禁用绑定）。</p><p className="eg-editor-note">删除只修改草稿，独立发布后才影响运行。</p></Dialog>}
  </div>;
  return <div className="pc-channel-management">
    <p className="pc-channel-hint">工程配置统一由 SCADA 保存。草稿、已发布版本和节点实际生效版本须分别核验。</p>
    <p className="pc-channel-hint">工程已发布版本：{context.activeRevisionId || '尚未发布'} · 当前查看：草稿</p>
    <div className="pc-channel-fields">
      <label htmlFor="draft-channel-revision"><span>草稿修订 ID</span><input id="draft-channel-revision" value={revisionId} disabled={!context.editable || busy || !!editor || scopeLocked} readOnly={acquisition} maxLength={64} onChange={event=>{cancel();lastCursor.current='';setRevisionId(event.target.value);setPage(null);setEditor(null);setSelected('');setDeletion(null);}}/></label>
      <label htmlFor="draft-channel-version"><span>草稿版本</span><input id="draft-channel-version" readOnly value={page?.revisionRowVersion || ''}/></label>
    </div>
    <div className="pc-channel-actions"><button className="pc-channel-button" id="draft-channel-check" disabled={!context.editable || busy || !revisionId} onClick={()=>load()}>读取通道列表</button><button className="pc-channel-button pc-primary" id="draft-channel-new" disabled={!canEdit || !!editor || !!deletion || scopeLocked} onClick={()=>{setEditing(false);setEditor({id:'',nodeId:'',protocol:'iec104',enabled:false,settings:defaultClientSettings()});}}>新建采集通道</button></div>
    <p id="draft-channel-message" className={failure?'pc-channel-error':'pc-channel-hint'} role={failure?'alert':'status'} aria-live="polite">{message}</p>
    {page && <><ChannelList channels={page.channels} selectedId={selected} onSelect={selectChannel} emptyText="当前草稿没有通道，可新建 IEC104 或 IEC61850 采集通道。"/>{page.afterChannelId && <button className="pc-channel-button" disabled={busy || !!editor} onClick={()=>load(false,true)}>返回首屏</button>}{page.nextAfterChannelId && <button className="pc-channel-button" disabled={busy || !!editor} onClick={()=>load(true)}>下一页通道</button>}</>}{details}
  </div>;
}
