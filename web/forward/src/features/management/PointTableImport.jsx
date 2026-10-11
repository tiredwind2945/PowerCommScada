import {useEffect, useId, useMemo, useRef, useState} from 'react';
import {IMPORT_COLUMNS, IMPORT_STATE_LABELS, createPointImportState, parseImportProject, readImportFile,
  importChannelOptions, importSelectionPatch, importInspectionPatch, importInspectionBody, importCreationBody, pointImportConflict,
  pointImportCommitError, pointImportAdoptionError, importJobIsActive, beginImportOperation, acceptImportResponse, acceptImportPage,
  importProgress, collectImportErrors} from './pointImport.mjs';

const display = value => value == null ? '—' : String(value);
const busyLabels = {file: '正在读取文件字节…', inspect: '服务器正在读取列与样例…', create: '正在创建后台解析任务…',
  cancel: '正在请求取消…', close: '正在取消未提交任务…', commit: '正在创建工程草稿…', report: '正在读取错误报告…'};
const phaseLabels = {archive: '检查 XLSX 文件容器', workbook: '读取工作表信息', strings: '读取共享字符串',
  worksheet: '读取所选工作表', rows: '读取并校验数据记录', complete: '文件解析完成'};

function ChannelChoice({project, direction, value, disabled, onChange}) {
  const listId = useId();
  const options = importChannelOptions(project, direction, value);
  const selected = project?.channels?.find(channel => channel?.id === value);
  return <label className="setting-field"><span>追加导入{direction === 'input' ? '采集 Client' : '转发 Server'}通道 ID</span>
    <input list={listId} value={value} disabled={disabled} autoComplete="off" placeholder="输入已有通道 ID 或名称，选择 ID" onChange={event => onChange(event.target.value)}/>
    <datalist id={listId}>{options.items.map(channel => <option key={channel.id} value={channel.id}>{display(channel.name || channel.id)}</option>)}</datalist>
    <small>{selected ? display(selected.name || selected.id) : '仅选择启用的 IEC104 通道'} · 最多提示 20 项{options.total > 20 ? `（匹配 ${options.total} 项，请继续输入）` : ''}</small>
  </label>;
}

function ImportPager({page, offset, disabled, onChange, label}) {
  return <div className="management-pager"><span>{label}共 {page?.total ?? '—'} 条 · 当前 {page?.items?.length ? offset + 1 : 0}～{offset + (page?.items?.length ?? 0)} · 每页 25 条</span>
    <button type="button" className="ghost-button" disabled={disabled || offset === 0} onClick={() => onChange(Math.max(0, offset - 25))}>上一页{label}</button>
    <button type="button" className="ghost-button" disabled={disabled || !page || offset + 25 >= page.total} onClick={() => onChange(offset + 25)}>下一页{label}</button>
  </div>;
}

export function PointTableImport({client, text, revision, serverRevision, disabled, state, setState, onCommitted, onFeedback, onError}) {
  const stateRef = useRef(state);
  const callbacks = useRef({onCommitted, onFeedback, onError});
  const completed = useRef(null);
  const reported = useRef(null);
  const [reportDownload, setReportDownload] = useState(null);
  stateRef.current = state;
  callbacks.current = {onCommitted, onFeedback, onError};
  const parsed = useMemo(() => {try {return {project: parseImportProject(text), error: ''};} catch (failure) {return {project: null, error: failure.message};}}, [text]);
  const context = {text, revision, serverRevision, disabled};
  const conflict = pointImportConflict(state, context);
  const setupBlocked = disabled || !parsed.project || !!state?.busy || !!state?.jobId || !!conflict;
  const job = state?.detail;
  const progress = importProgress(job);
  const activeJob = !state?.jobMissing && importJobIsActive(job);
  const commitError = pointImportCommitError(state, context);
  const adoptionError = state?.commitResult ? pointImportAdoptionError(state, context) : '';
  const rowLabel = state?.format === 'xlsx' ? '工作表行号' : '文件记录号';

  useEffect(() => {
    const result = state?.commitResult;
    if (!result || completed.current === result) return;
    if (pointImportAdoptionError(state, {text, revision, serverRevision, disabled})) return;
    completed.current = result;
    callbacks.current.onCommitted(result.configuration);
    setState(current => current?.commitResult === result ? null : current);
  }, [state?.commitResult, text, revision, serverRevision, disabled, setState]);

  useEffect(() => {
    const report = state?.reportResult;
    if (!report) {setReportDownload(null); return;}
    const url = URL.createObjectURL(new Blob([JSON.stringify(report, null, 2)], {type: 'application/json'}));
    setReportDownload({report, url});
    if (reported.current !== report) {
      reported.current = report;
      callbacks.current.onFeedback(`已生成 ${report.returnedErrors} 条错误的 JSON 报告（最多 1000 条）${report.truncated ? '，报告已标记截断' : ''}；请点击报告链接下载。`);
    }
    return () => URL.revokeObjectURL(url);
  }, [state?.reportResult]);

  useEffect(() => {
    if (!state?.jobId || state.busy || state.jobMissing) return;
    let cancelled = false, timer;
    const token = {sessionId: state.sessionId, requestId: state.requestId, jobId: state.jobId};
    const offsets = state.offsets;
    async function read() {
      setState(current => acceptImportResponse(current, token, {reading: true}));
      const results = await Promise.allSettled([
        client.pointImportJob(token.jobId), client.pointImportRows(token.jobId, offsets.preview, 25), client.pointImportErrors(token.jobId, offsets.errors, 25),
      ]);
      if (cancelled) return;
      const error = results.find(result => result.status === 'rejected')?.reason;
      const detail = results[0].status === 'fulfilled' ? results[0].value : null;
      const missing = error?.status === 404;
      setState(current => {
        let next = acceptImportResponse(current, token, {reading: false, error: error || null, jobMissing: missing, ...(detail ? {detail} : {})});
        if (next === current) return current;
        if (results[1].status === 'fulfilled') next = acceptImportPage(next, {sessionId: token.sessionId, jobId: token.jobId, kind: 'preview', offset: offsets.preview}, results[1].value);
        if (results[2].status === 'fulfilled') next = acceptImportPage(next, {sessionId: token.sessionId, jobId: token.jobId, kind: 'errors', offset: offsets.errors}, results[2].value);
        if (next.closeAfterCancel && !importJobIsActive(next.detail)) return null;
        return next;
      });
      if (error) callbacks.current.onError(error);
      if (!missing && importJobIsActive(detail ?? stateRef.current?.detail)) timer = window.setTimeout(read, 2000);
    }
    read();
    return () => {cancelled = true; window.clearTimeout(timer);};
  }, [client, state?.sessionId, state?.jobId, state?.busy, state?.requestId, state?.jobMissing, state?.offsets.preview, state?.offsets.errors, setState]);

  function open() {
    try {setState(createPointImportState(context)); onError(null); onFeedback('追加导入表单已打开；提交前不会改变工程草稿或运行配置。');}
    catch (error) {onError(error);}
  }

  function patch(values) {
    setState(current => current && !current.busy && !current.jobId ? {...current, ...importSelectionPatch(current, values)} : current);
  }

  async function run(kind, work, resultPatch) {
    const current = stateRef.current;
    let next;
    try {next = beginImportOperation(current, kind);} catch (error) {onError(error); return;}
    const token = {sessionId: next.sessionId, requestId: next.requestId, ...(next.jobId ? {jobId: next.jobId} : {})};
    setState(previous => previous && previous.sessionId === current.sessionId && previous.requestId === current.requestId && previous.jobId === current.jobId && !previous.busy
      ? {...previous, requestId: next.requestId, busy: kind, error: null} : previous);
    onError(null);
    try {
      const result = await work(current);
      setState(previous => acceptImportResponse(previous, token, {busy: null, ...resultPatch(result, current)}));
    } catch (error) {
      setState(previous => acceptImportResponse(previous, token, {busy: null, error, ...(current?.jobId && error.status === 404 ? {jobMissing: true} : {})}));
      callbacks.current.onError(error);
    }
  }

  function close() {
    if (!state || state.busy || activeJob) return;
    if (job?.state === 'ready' && !state.jobMissing) {
      run('close', current => client.cancelPointImport(current.jobId), detail => ({detail, confirmed: false, closeAfterCancel: true}));
      return;
    }
    setState(null); onError(null); onFeedback('已关闭追加导入，放弃未提交文件和列选择；工程草稿与运行配置未因此变化。');
  }

  function changePage(kind, offset) {
    setState(current => current ? {...current, offsets: {...current.offsets, [kind]: offset}, [kind]: null} : current);
  }

  return <section className="panel management-section management-point-import">
    <h2>CSV / TSV / XLSX 点表追加导入</h2><p>追加到已有启用的 IEC104 采集 Client 与转发 Server，不替换现有点。服务器解析 UTF-8 CSV / TSV 或 XLSX 工作表并执行工程预检；仅支持 TI 1 单点遥信和 TI 13 短浮点遥测。文件最多 2 MiB、10000 条数据记录（CSV 引号内换行不另计记录）。</p>
    <p>XLSX 须选择工作表和表头行；不支持 XLS、XLSM、XLSB、ODS 或加密工作簿，服务器拒绝公式，不读取公式缓存值。</p>
    {!state ? <button type="button" className="primary-button" disabled={disabled || !parsed.project || revision == null} onClick={open}>开始追加导入</button> : <>
      <p>基于草稿 {state.baselineRevision}{state.file && ` · ${state.file.name} · ${state.file.size} 字节`}{state.busy && ` · ${busyLabels[state.busy] || '请求处理中…'}`}</p>
      {state.busy && <p role="status">{busyLabels[state.busy]}</p>}
      {!state.jobId && <>
        <div className="management-filters"><label className="setting-field"><span>导入文件格式</span><select value={state.format} disabled={setupBlocked} onChange={event => patch({format: event.target.value})}><option value="csv">CSV（逗号分隔）</option><option value="tsv">TSV（制表符分隔）</option><option value="xlsx">XLSX（Excel 工作簿）</option></select></label>
          <label className="management-import">选择 CSV / TSV / XLSX 文件<input type="file" accept=".csv,.tsv,.xlsx,text/csv,text/tab-separated-values,text/plain,application/vnd.openxmlformats-officedocument.spreadsheetml.sheet" disabled={setupBlocked} onChange={event => {
            const file = event.target.files?.[0]; event.target.value = ''; if (!file) return;
            run('file', current => readImportFile(file, current.format), (result, current) => importSelectionPatch(current, result));
          }}/></label>
          <div className="management-filter-actions"><button type="button" className="primary-button" disabled={setupBlocked || !state.file} onClick={() => run('inspect', current => client.inspectPointImport(importInspectionBody(current.format === 'xlsx' ? {...current, sheetName: ''} : current)), (inspection, current) => importInspectionPatch(current, inspection))}>{state.format === 'xlsx' ? '服务器读取工作表列表' : '服务器读取列与样例'}</button></div>
        </div>
        {state.format === 'xlsx' && state.sheets.length > 0 && <>
          <div className="management-filters"><label className="setting-field"><span>XLSX 工作表</span><select value={state.sheetName} disabled={setupBlocked} onChange={event => patch({sheetName: event.target.value})}><option value="">请选择工作表</option>{state.sheets.map(sheet => <option key={sheet.name} value={sheet.name}>{display(sheet.name)}{{hidden: '（隐藏）', veryHidden: '（深度隐藏）'}[sheet.state] || ''}</option>)}</select></label>
            <label className="setting-field"><span>XLSX 表头行号</span><input type="number" min="1" max="1000" step="1" value={state.headerRow} disabled={setupBlocked} onChange={event => patch({headerRow: event.target.value === '' ? '' : Number(event.target.value)})}/><small>工作表实际行号，须为 1～1000 的整数。</small></label>
            <div className="management-filter-actions"><button type="button" className="primary-button" disabled={setupBlocked || !state.sheetName} onClick={() => run('inspect', current => client.inspectPointImport(importInspectionBody(current)), (inspection, current) => importInspectionPatch(current, inspection))}>服务器读取所选表头与样例</button></div>
          </div>
          {!state.inspection && <p role="status">已发现 {state.sheets.length} 个工作表。选择工作表和表头行后，请重新读取列与样例，再选择列映射。</p>}
        </>}
        {state.inspection && <>
          <p>来源 SHA-256：{state.inspection.source.sha256} · 文件列 {state.inspection.headers.length} 个。下方只展示服务器返回的最多 5 条样例，不代表完整校验通过。</p>
          {state.format === 'xlsx' && <p>已读取工作表 {display(state.inspection.source.sheetName)} · 表头行 {display(state.inspection.source.headerRow)}。</p>}
          {!state.inspection.headers.length && <p role="alert">当前表头行没有可映射列；请调整表头行或工作表，再由服务器重新读取。</p>}
          <div className="data-table-scroll"><table className="semantic-table management-table"><thead><tr><th>{rowLabel}</th>{state.inspection.headers.map(header => <th key={header.index}>{header.index + 1} · {header.name || '空表头'}</th>)}</tr></thead><tbody>{state.inspection.sampleRows.map(row => <tr key={row.row}><td>{row.row}</td>{state.inspection.headers.map(header => <td key={header.index}>{display(row.cells[header.index])}</td>)}</tr>)}</tbody></table>{!state.inspection.sampleRows.length && <div className="table-empty">文件暂无数据样例；创建任务后由服务器完整检查。</div>}</div>
          <div className="management-filters">{IMPORT_COLUMNS.map(column => <label className="setting-field" key={column.key}><span>导入列映射 · {column.label}{column.required ? '（必填）' : '（可选）'}</span><select value={state.mapping[column.key] ?? ''} disabled={setupBlocked} onChange={event => patch({mapping: {...state.mapping, [column.key]: event.target.value === '' ? '' : Number(event.target.value)}})}><option value="">{column.required ? '请选择文件列' : '不导入该字段'}</option>{state.inspection.headers.map(header => <option key={header.index} value={header.index}>{header.index + 1} · {header.name || '空表头'}</option>)}</select></label>)}
            <ChannelChoice project={parsed.project} direction="input" value={state.inputChannelId} disabled={setupBlocked} onChange={inputChannelId => patch({inputChannelId})}/>
            <ChannelChoice project={parsed.project} direction="output" value={state.outputChannelId} disabled={setupBlocked} onChange={outputChannelId => patch({outputChannelId})}/>
          </div>
          <button type="button" className="primary-button" disabled={setupBlocked || !state.inspection.headers.length} onClick={() => run('create', current => client.createPointImport(importCreationBody(current, context)), detail => ({jobId: detail.id, detail, preview: null, errors: null, offsets: {preview: 0, errors: 0}, confirmed: false, jobMissing: false}))}>创建后台导入任务</button>
        </>}
      </>}
      {state.jobId && <>
        <div className="panel-heading"><h3>导入任务 {state.jobId}</h3><span>{IMPORT_STATE_LABELS[job?.state] || '正在读取任务状态'}{state.reading && ' · 正在读取详情'}</span></div>
        <p>解析在服务端继续，切换页面后文件、任务和分页位置仍保留。服务重启会清除未提交任务；任务过期于 {job?.expiresAt ? new Date(job.expiresAt).toLocaleString() : '—'}，已提交记录另行持久保存。</p>
        {job?.source?.format === 'xlsx' && <p>来源工作表 {display(job.source.sheetName)} · 表头行 {display(job.source.headerRow)}。</p>}
        {job?.progress?.phase && <p role="status">服务器解析阶段：{phaseLabels[job.progress.phase] || display(job.progress.phase)}。</p>}
        <div className="management-revisions"><div><span>文件已读取 / 总字节</span><strong>{display(progress.bytesRead)} / {display(progress.bytesTotal)}</strong></div><div><span>实际已读取数据记录</span><strong>{display(progress.rowsRead)}</strong></div><div><span>有效 / 无效数据记录</span><strong>{display(job?.statistics?.validRows)} / {display(job?.statistics?.invalidRows)}</strong></div><div><span>错误 / 工程预检</span><strong>{display(job?.statistics?.errorCount)} / {{pending: '待预检', passed: '通过', failed: '未通过'}[job?.preflight?.state] || '—'}</strong></div></div>
        {progress.percent !== null && <p>文件读取进度 {progress.percent.toFixed(1)}% <progress max="100" value={progress.percent}/> · 读取完成后仍须工程预检。</p>}
        {job?.error && <p role="alert">{job.error.code} · {job.error.message}</p>}
        {state.jobMissing && <p role="alert">任务已失效或服务已重启。最近详情保留供核查；请关闭本次导入后重新创建。</p>}
        {job?.statistics?.errorsTruncated && <p role="status">错误总数为 {job.statistics.errorCount}，服务器仅保留最多 1000 条错误；下载报告会标记截断。</p>}
        <div className="management-row-actions"><button type="button" className="ghost-button" disabled={!!state.busy || state.jobMissing || job?.state === 'committed' || job?.state === 'cancelled' || job?.state === 'cancelling'} onClick={() => run('cancel', current => client.cancelPointImport(current.jobId), detail => ({detail, confirmed: false}))}>取消后台任务</button><button type="button" className="ghost-button" disabled={!!state.busy || state.reading || state.jobMissing} onClick={() => setState(current => current ? {...current, requestId: current.requestId + 1, error: null} : current)}>刷新导入详情</button><button type="button" className="ghost-button" disabled={!!state.busy || !job || state.jobMissing || !job.statistics?.errorCount} onClick={() => run('report', current => collectImportErrors(client, current.detail), reportResult => ({reportResult: {...reportResult, exportedAt: new Date().toISOString()}}))}>生成错误 JSON（最多 1000 条）</button>
          {reportDownload && reportDownload.report === state.reportResult && <a className="ghost-button" href={reportDownload.url} download={`forwarder-import-errors-${state.reportResult.jobId}.json`}>下载已生成错误 JSON（{state.reportResult.returnedErrors} 条{state.reportResult.truncated ? '，已截断' : ''}）</a>}
        </div>
        <h3>服务端分页预览</h3><div className="data-table-scroll"><table className="semantic-table management-table"><thead><tr><th>{rowLabel}</th><th>点位 ID / 名称</th><th>TI</th><th>采集 / 转发 IOA</th><th>单位 / 描述</th><th>记录校验</th></tr></thead><tbody>{(state.preview?.items ?? []).map(row => <tr key={row.row}><td>{row.row}</td><td>{row.id}<small>{row.name}</small></td><td>{row.type}</td><td>{row.inputIoa} / {row.outputIoa}</td><td>{display(row.unit)}<small>{row.description}</small></td><td>{row.valid ? '记录字段通过' : '记录字段未通过'}</td></tr>)}</tbody></table>{!state.preview?.items.length && <div className="table-empty">{state.preview ? '当前页暂无可预览数据记录。' : '正在读取服务端预览。'}</div>}</div>
        <ImportPager label="预览" page={state.preview} offset={state.offsets.preview} disabled={!!state.busy || state.reading || state.jobMissing} onChange={offset => changePage('preview', offset)}/>
        <h3>服务端分页错误</h3><div className="data-table-scroll"><table className="semantic-table management-table"><thead><tr><th>{rowLabel}</th><th>文件列号</th><th>错误码</th><th>原因</th></tr></thead><tbody>{(state.errors?.items ?? []).map((row, index) => <tr key={`${row.row}-${row.code}-${state.offsets.errors + index}`}><td>{display(row.row)}</td><td>{row.column == null ? '工程 / 整条记录' : row.column + 1}</td><td>{row.code}</td><td>{row.message}</td></tr>)}</tbody></table>{!state.errors?.items.length && <div className="table-empty">{state.errors ? '当前已保留错误页为空；任务完成与工程预检状态仍以服务端为准。' : '正在读取服务端错误。'}</div>}</div>
        <ImportPager label="错误" page={state.errors} offset={state.offsets.errors} disabled={!!state.busy || state.reading || state.jobMissing} onChange={offset => changePage('errors', offset)}/>
        {job?.state === 'ready' && <><div className="management-row-actions"><label><input type="checkbox" checked={state.confirmed} disabled={disabled || !!state.busy || !!conflict || state.jobMissing} onChange={event => setState(current => current ? {...current, confirmed: event.target.checked} : current)}/> 确认追加 {display(job.statistics?.validRows)} 个点及输入/输出绑定到草稿 {job.baseRevision}，保留现有点；提交后仍须校验、应用</label></div><button type="button" className="primary-button" disabled={!!state.busy || !!commitError} onClick={() => run('commit', current => {
          const reason = pointImportCommitError(current, context); if (reason) throw new Error(reason);
          return client.commitPointImport(current.jobId, current.baselineRevision);
        }, commitResult => ({detail: commitResult.job, commitResult, confirmed: false}))}>确认提交导入草稿</button>{commitError && <p>{commitError}</p>}</>}
        {job?.state === 'committed' && <p role="status">任务已创建草稿 {job.committedRevision}。当前运行配置不会自动应用；如服务草稿后来再次变化，请关闭导入并重新读取最新草稿。</p>}
      </>}
      {conflict && <p role="alert">{conflict}</p>}
      {adoptionError && <p role="alert">{adoptionError}</p>}
      {state.error && <p role="alert">{state.error.code && `${state.error.code} · `}{state.error.message}{state.error.traceId && ` · 追踪 ID ${state.error.traceId}`}</p>}
      <div className="management-row-actions"><button type="button" className="ghost-button" disabled={!!state.busy || activeJob} onClick={close}>{job?.state === 'ready' ? '取消未提交任务并关闭导入' : '关闭导入并放弃未提交内容'}</button>{activeJob && <small>请先取消后台任务，等待服务器确认终态后再关闭。</small>}</div>
    </>}
    {parsed.error && <p role="alert">{parsed.error} 请先处理工程配置。</p>}
  </section>;
}
