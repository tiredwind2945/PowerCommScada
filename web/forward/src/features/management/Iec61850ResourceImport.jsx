import {useMemo, useState} from 'react';
import {createResourceState, parseResourceProject, readSclFile, resourceDraftConflict, acceptResourceResponse,
  writeResourceDraft, resourceReferences, pageCatalog} from './iec61850Resource.mjs';

const display = value => value == null ? '—' : String(value);

function Catalog({catalog}) {
  const [kind, setKind] = useState('points');
  const [query, setQuery] = useState('');
  const [offset, setOffset] = useState(0);
  const page = pageCatalog(catalog, kind, query, offset);
  const labels = {ieds: 'IED', points: '可映射数据点', reports: '报告控制块'};
  return <section aria-label="服务器解析的 SCL 目录">
    <h4>SCL 服务目录</h4><p>原件包含 IED {catalog.totals?.ieds ?? '—'}、可映射数据点 {catalog.totals?.points ?? '—'}、报告 {catalog.totals?.reports ?? '—'}；未支持字段 {catalog.totals?.unsupported ?? '—'}。仅展示服务器可预检的 ST / MX 类型，不把未支持字段自动转换为点位。</p>
    {catalog.truncated && <p role="status">目录已截断，每类最多返回 1000 项；未展示的引用可手填，完整原件仍用于服务器预检。</p>}
    <div className="management-row-actions">{Object.entries(labels).map(([key, label]) => <button type="button" key={key} className={key === kind ? 'primary-button' : 'ghost-button'} aria-pressed={kind === key} onClick={() => {setKind(key); setQuery(''); setOffset(0);}}>{label}</button>)}</div>
    <label className="setting-field"><span>搜索已返回的 SCL 目录</span><input value={query} onChange={event => {setQuery(event.target.value); setOffset(0);}} placeholder="IED、AccessPoint、domain 或引用"/></label>
    <div className="data-table-scroll"><table className="semantic-table management-table"><thead><tr><th>IED / AccessPoint</th><th>domain / 引用</th><th>类型 / 内容</th></tr></thead><tbody>{page.items.map((item, index) => <tr key={index}>
      <td>{display(item.ied ?? item.name)}<small>{kind === 'ieds' ? (Array.isArray(item.accessPoints) ? item.accessPoints.map(display).join('、') : '—') : display(item.accessPoint)}</small></td>
      <td>{kind === 'ieds' ? '—' : <>{display(item.domain)}<small>{display(item.valueReference ?? item.reportControlReference)}</small></>}</td>
      <td>{kind === 'points' ? <>{['状态', '测量'][item.kind] ?? '未知种类'} · {['Boolean', 'Integer', 'Real'][item.valueType] ?? '未知值类型'} · {display(item.fc)}<small>q：{display(item.qualityReference)} · t：{display(item.timestampReference)}</small></> : kind === 'reports' ? <>{item.buffered ? 'BRCB' : 'URCB'}<small>{display(item.dataset)}</small></> : '服务模型'}</td>
    </tr>)}</tbody></table>{!page.items.length && <p className="table-empty">没有符合搜索的目录项。</p>}</div>
    <div className="management-pager"><span>已返回目录匹配 {page.total} 条 · {page.total ? page.offset + 1 : 0}～{page.offset + page.items.length} · 每页 25 条</span>
      <button type="button" className="ghost-button" disabled={page.offset === 0} onClick={() => setOffset(Math.max(0, page.offset - 25))}>上一页目录</button>
      <button type="button" className="ghost-button" disabled={page.offset + 25 >= page.total} onClick={() => setOffset(page.offset + 25)}>下一页目录</button></div>
  </section>;
}

export function Iec61850ResourceImport({client, text, revision, disabled, state, setState, catalogs, onCatalog, onChange, onFeedback, onError}) {
  const parsed = useMemo(() => {try {return {project: parseResourceProject(text), error: ''};} catch (error) {return {project: null, error: error.message};}}, [text]);
  const project = parsed.project;
  const resources = project?.iec61850Resources ?? [];
  const conflict = resourceDraftConflict(state, text, revision);
  const locked = disabled || !project || !!state?.busy || !!conflict;
  function open(mode = 'upload', resource) {
    try {setState(createResourceState({text, revision, mode, resource})); onError(null); onFeedback('SCL 表单已打开；解析与查看目录不会保存或应用工程。');}
    catch (error) {onError(error);}
  }
  async function run(kind, work, resultPatch) {
    if (!state || locked) return;
    const token = {sessionId: state.sessionId, requestId: state.requestId + 1};
    setState(current => current?.sessionId === state.sessionId && current.requestId === state.requestId && !current.busy ? {...current, requestId: token.requestId, busy: kind, error: null} : current);
    onError(null);
    try {
      const result = await work();
      setState(current => acceptResourceResponse(current, token, {busy: null, ...resultPatch(result)}));
    } catch (error) {
      setState(current => acceptResourceResponse(current, token, {busy: null, error}));
      onError(error);
    }
  }
  function write() {
    if (locked || !state) return;
    try {
      const next = writeResourceDraft({text, revision, state});
      if (state.inspection) onCatalog(state.inspection.resource.id, state.inspection.catalog);
      onChange(next); setState(null); onError(null);
      onFeedback(state.mode === 'delete' ? '未引用的 SCL 原件已从工程编辑区删除，尚未保存或应用。' : 'SCL 原件已写入工程编辑区（相同 SHA256 幂等保留），尚未保存或应用。请创建 MMS 通道及绑定后保存、校验并应用。');
    } catch (error) {onError(error); setState(current => current ? {...current, error} : current);}
  }
  const refs = state?.mode === 'delete' ? resourceReferences(project, state.resourceId) : [];
  return <section className="panel management-section management-iec61850-resources">
    <h2>IEC61850 SCL 原件与服务目录</h2>
    <p>浏览器上传原始字节，服务器解析 SCL；支持 SCD / ICD / CID / SCL 原件。单件最多 2 MiB，最多 4 件且原件合计不超过 4 MiB。原件随本地工程草稿、校验、应用、回滚和 JSON 导出保存；不自动修改运行服务。</p>
    {parsed.error && <p role="alert">{parsed.error}</p>}
    <div className="management-row-actions"><button type="button" className="primary-button" disabled={disabled || !project || !!state} onClick={() => open()}>导入 SCL 原件</button></div>
    <div className="data-table-scroll"><table className="semantic-table management-table"><thead><tr><th>原件</th><th>资源 ID · SHA256</th><th>引用通道</th><th>操作</th></tr></thead><tbody>{resources.slice(0, 4).map((resource, index) => <tr key={index}>
      <td>{display(resource?.fileName)}</td><td className="mono">{display(resource?.id)}</td><td>{resourceReferences(project, resource?.id).length}</td><td><div className="management-row-actions">
        <button type="button" className="text-button" disabled={disabled || !!state || typeof resource?.contentBase64 !== 'string'} onClick={() => open('inspect', resource)}>解析已有原件</button>
        <button type="button" className="text-button" disabled={disabled || !!state || !resource?.id} onClick={() => open('delete', resource)}>删除未引用原件</button></div>{catalogs?.[resource?.id] && <small>服务目录已在本次连接读取</small>}</td>
    </tr>)}</tbody></table>{!resources.length && <p className="table-empty">工程尚无 SCL 原件。</p>}</div>
    {resources.length > 4 && <p role="alert">工程原件超过 4 件，请先修正高级 JSON。</p>}
    {state && <>
      <h3>{state.mode === 'delete' ? '确认删除 SCL 原件' : state.mode === 'inspect' ? '解析工程中已有原件' : '导入 SCL 原件'} · 基于草稿 {state.baselineRevision}</h3>
      {state.mode === 'delete' ? <>
        <p>原件 {display(state.resourceId)}。当前编辑区共有 {refs.length} 个通道引用（包括禁用通道）；存在引用时禁止删除。</p>
        {refs.slice(0, 25).map((channel, index) => <p key={index}>{display(channel.id)} · {display(channel.name)}</p>)}
        <label className="pc-channel-check"><input type="checkbox" checked={state.confirmed} disabled={locked || refs.length > 0} onChange={event => setState(current => current ? {...current, confirmed: event.target.checked} : current)}/><span>确认从工程编辑区删除未引用原件；仍须保存、校验并应用</span></label>
      </> : <>
        {state.mode === 'upload' && <label className="setting-field"><span>SCL 原件文件</span><input type="file" accept=".scd,.icd,.cid,.scl" disabled={locked} onChange={event => {const file = event.target.files?.[0]; event.target.value = ''; if (file) run('file', () => readSclFile(file), result => ({file: result, inspection: null}));}}/></label>}
        {state.file && <p>{display(state.file.name)}{state.file.size ? ` · ${state.file.size} 字节` : ''}</p>}
        <button type="button" className="ghost-button" disabled={locked || !state.file} onClick={() => run('inspect', () => client.inspectIec61850Resource({fileName: state.file.name, contentBase64: state.file.contentBase64}), inspection => ({inspection}))}>服务器解析 SCL 原件</button>
        {state.inspection && <><p>已解析 {state.inspection.bytes} 字节 · SHA256 {state.inspection.resource.id}</p><Catalog key={`${state.sessionId}-${state.requestId}`} catalog={state.inspection.catalog}/></>}
      </>}
      {state.busy && <p role="status">{state.busy === 'file' ? '正在读取原件字节…' : '服务器正在解析 SCL…'}</p>}
      {state.error && <p role="alert">{state.error.message || String(state.error)}</p>}{conflict && <p role="alert">{conflict}</p>}
      <div className="management-row-actions">{state.mode !== 'inspect' && <button type="button" className="primary-button" disabled={locked || (state.mode === 'delete' ? !state.confirmed || refs.length > 0 : !state.inspection)} onClick={write}>{state.mode === 'delete' ? '确认删除并写入编辑区' : '将 SCL 原件写入工程编辑区'}</button>}
        <button type="button" className="ghost-button" disabled={!!state.busy} onClick={() => {if (state.inspection) onCatalog(state.inspection.resource.id, state.inspection.catalog); setState(null); onFeedback(state.mode === 'inspect' ? '已关闭原件解析，目录可供 MMS 表单选择；工程未修改。' : '已关闭 SCL 表单；未写入的原件已放弃。');}}>关闭 SCL 表单</button></div>
    </>}
  </section>;
}
