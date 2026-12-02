import React, {useEffect, useMemo, useRef, useState} from 'react';
import {createLocalForwardClient} from '../../features/project/local-forward-client.mjs';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {TablePagination} from '../../shared/ui/TablePagination.jsx';

const categories = [
  ['channels', '采集通道'],
  ['points', '采集点'],
  ['destinations', '转发目标'],
  ['mappings', '转发映射'],
];

const typeLabels = {single_point:'遥信', double_point:'双点遥信', analog:'遥测', counter:'累计量'};
const changeLabels = {added:'新增', changed:'调整', removed:'移除'};

export function mcpDraftDifferences(current, draft) {
  return Object.fromEntries(categories.map(([key]) => {
    const before = new Map(current[key].map(value => [value.id, value]));
    const rows = [];
    for (const after of draft[key]) {
      const old = before.get(after.id);
      before.delete(after.id);
      if (!old || JSON.stringify(old) !== JSON.stringify(after)) {
        rows.push({change:old?'changed':'added', before:old, after});
      }
    }
    for (const old of before.values()) rows.push({change:'removed', before:old});
    if (key === 'mappings') rows.sort((a,b) => {
      const left=a.after||a.before, right=b.after||b.before;
      return left.destinationId.localeCompare(right.destinationId) ||
        (left.address ?? left.monitorIndex ?? 0) - (right.address ?? right.monitorIndex ?? 0) ||
        left.id.localeCompare(right.id);
    });
    return [key, rows];
  }));
}

function address(value) {
  return [value.address, value.port].filter(part => part !== undefined).join(' / ');
}

function mappingAddress(row) {
  if (row.monitorIndex !== undefined) return `索引 ${row.monitorIndex} · ${row.key}`;
  if (row.key !== undefined) return row.key;
  if (row.table !== undefined) return `${row.unitId ?? 1} / ${row.table} / ${row.address}（${row.registerCount ?? 1}）`;
  return `IOA ${row.address} · 类型 ${row.typeId}`;
}

export function McpGrantSettings({csrfToken,onSessionExpired}) {
  const client = useMemo(() => createLocalForwardClient({csrfToken}), [csrfToken]);
  const sessionExpired = useRef(onSessionExpired);
  sessionExpired.current = onSessionExpired;
  const [grant, setGrant] = useState(null);
  const [message, setMessage] = useState('');
  const [busy, setBusy] = useState(false);
  const [reload, setReload] = useState(0);
  useEffect(() => {
    const abort = new AbortController();
    client.readMcpGrant(abort.signal).then(setGrant, error => {
      if (!abort.signal.aborted) {
        setMessage(error.status===404?'当前独立实例未提供本机 MCP 接入。':error.message);
        if (error.status === 401) sessionExpired.current?.();
      }
    });
    return () => abort.abort();
  }, [client, reload]);
  async function toggle() {
    setBusy(true);
    setMessage('');
    try {setGrant(await client.setMcpGrant(!grant.enabled));}
    catch (error) {
      setGrant(null);
      setMessage(error.message);
      if (error.status === 401) sessionExpired.current?.();
    } finally {setBusy(false);}
  }
  return <section className="ps-advanced-action">
    <div><h3>Codex 接入</h3>
      <p>{grant ? (grant.enabled?'已启用 · 允许本机编制草稿':'已关闭') : message ? '授权状态不可用' : '正在读取授权状态…'}</p>
      {message && <p role="alert">{message}</p>}
    </div>
    {grant ? <button type="button" className="eg-button" disabled={busy} onClick={toggle}>
      {grant.enabled?'撤销接入':'启用接入'}</button>
      : message && <button type="button" className="eg-button" onClick={()=>{setMessage('');setReload(value=>value+1);}}>重新读取</button>}
  </section>;
}

export function McpDraftReview({draftId,csrfToken,onSessionExpired,onClose,onPublish,busy,blocked,publishError}) {
  const client = useMemo(() => createLocalForwardClient({csrfToken}), [csrfToken]);
  const sessionExpired = useRef(onSessionExpired);
  sessionExpired.current = onSessionExpired;
  const [result, setResult] = useState(null);
  const [error, setError] = useState('');
  const [category, setCategory] = useState('channels');
  const [page, setPage] = useState(1);
  const [pageSize, setPageSize] = useState(50);
  useEffect(() => {
    const abort = new AbortController();
    async function load() {
      try {
        const {configuration,draft} = await client.readDraft(draftId,abort.signal);
        if (draft.source !== 'codexMcp') throw Error('此草稿没有 Codex 操作回执。');
        const current = await client.read(abort.signal);
        if (abort.signal.aborted) return;
        const sameBase = current.generation === draft.baseGeneration;
        const difference = sameBase ? mcpDraftDifferences(current.configuration,configuration) : null;
        if (difference && !difference.channels.length && difference.mappings.length) setCategory('mappings');
        setResult({draft, difference,
          points:new Map([...current.configuration.points,...configuration.points].map(row=>[row.id,row])),
          channels:new Map([...current.configuration.channels,...configuration.channels].map(row=>[row.id,row])),
          destinations:new Map([...current.configuration.destinations,...configuration.destinations].map(row=>[row.id,row]))});
      } catch (cause) {
        if (abort.signal.aborted) return;
        setError(cause.message);
        if (cause.status === 401) sessionExpired.current?.();
      }
    }
    void load();
    return () => abort.abort();
  }, [client,draftId]);

  const changes = result?.difference?.[category] || [];
  const render = row => {
    if (!row) return '—';
    if (category==='channels') {
      const file=row.pointTable?.file;
      return [address(row), row.commonAddress!==undefined?`公共地址 ${row.commonAddress}`:'',
        file?.name, file?.sha256, row.enabled===false?'停用':''].filter(Boolean).join(' · ');
    }
    if (category==='points') {
      return [result.channels.get(row.channelId)?.name,typeLabels[row.type] || row.type,
        `IOA ${row.address}`,row.unit,row.enabled===false?'停用':''].filter(Boolean).join(' · ');
    }
    if (category==='destinations') return [row.protocol,address(row),row.enabled===false?'停用':''].filter(Boolean).join(' · ');
    const target=result.destinations.get(row.destinationId)?.name || row.destinationId;
    return [target,mappingAddress(row),row.operation==='scaleOffset'?`倍率 ${row.scale} · 偏移 ${row.offset}`:'',
      row.enabled===false?'停用':''].filter(Boolean).join(' · ');
  };
  const caption = result?.draft.state==='published'?'此草稿已有发布回执。':
    result?.draft.state==='publishing'?'此草稿的发布结果正在核验。':
      result?.draft.state==='failed'?'此草稿发布失败，请核查原操作。':
        result&&!result.difference?'生效配置已变化，请重新生成草稿。':'';
  return <Dialog title="核对 Codex 草稿" wide busy={busy} onClose={onClose}
    footer={<><button type="button" className="eg-button" disabled={busy} onClick={onClose}>关闭</button>
      <button type="button" className="eg-button primary" disabled={busy||blocked||!result?.difference||result.draft.state!=='draft'}
        onClick={()=>onPublish(result.draft)}>确认并发布</button></>}>
    {error ? <p role="alert">{error}</p> : !result ? <p role="status">正在读取草稿…</p> : <>
      <p>草稿 {result.draft.draftId} · 基础代次 {result.draft.baseGeneration}</p>
      {caption && <p role="status">{caption}</p>}
      {publishError && <p className="ps-message ps-error" role="alert">{publishError}</p>}
      {result.difference && <>
        <nav className="pc-tabs" aria-label="草稿差异类型">{categories.map(([key,label])=>
          <button type="button" className="pc-tab" key={key} aria-pressed={category===key}
            onClick={()=>{setCategory(key);setPage(1);}}>{label}（{result.difference[key].length}）</button>)}</nav>
        {changes.length ? <div className="ps-map-table"><table><thead><tr>
          <th scope="col">操作</th><th scope="col">对象</th><th scope="col">当前</th><th scope="col">草稿</th>
        </tr></thead><tbody>{changes.slice((page-1)*pageSize,page*pageSize).map(({change,before,after})=>{
          const row=after||before;
          const label=category==='mappings'?result.points.get(row.pointId)?.name || row.pointId:row.name || row.id;
          return <tr key={row.id}><td>{changeLabels[change]}</td><th scope="row">{label}</th>
            <td>{render(before)}</td><td>{render(after)}</td></tr>;
        })}</tbody></table></div> : <p>所选类型没有变更。</p>}
        {changes.length>0 && <TablePagination pageNumber={page} pageSize={pageSize} totalCount={changes.length}
          totalPages={Math.ceil(changes.length/pageSize)} onPage={setPage} onPageSize={size=>{setPageSize(size);setPage(1);}}
          itemLabel="项"/>}
      </>}
    </>}
  </Dialog>;
}
