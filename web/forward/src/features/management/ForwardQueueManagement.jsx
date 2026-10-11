import {useState} from 'react';
import {storageBytes} from './storageMaintenance.mjs';
import {beginQueueDisposition, queueDispositionRequest, queueRestoreRequest} from './forwardQueueManagement.mjs';

const show = value => value == null ? '—' : String(value);
function download(name, data) {
  const url=URL.createObjectURL(new Blob([JSON.stringify(data,null,2)],{type:'application/json'}));
  const link=document.createElement('a');link.href=url;link.download=name;link.click();
  window.setTimeout(()=>URL.revokeObjectURL(url),1000);
}

export function ForwardQueueManagement({client, snapshot, disabled, restoreDisabled, draftRevision, state, setState, onFeedback, onError, onRestored, onNavigate}) {
  const [error,setError]=useState('');
  const scope=state?.scopePage?.items?.find(item=>item.scope===state.selected);
  const busy=Boolean(state?.pending);
  const update=values=>setState(current=>({...current,...values}));
  const writable=!disabled && !busy;

  async function run(work, message) {
    const key=crypto.randomUUID();update({pending:key});setError('');
    try {
      const values=await work();
      setState(current=>current.pending===key?{...current,...values,pending:null}:current);
      if (message) onFeedback(message);
    } catch (failure) {onError(failure);}
    finally {setState(current=>current.pending===key?{...current,pending:null}:current);}
  }
  function scopes(offset=0) {return run(async()=>({scopePage:await client.forwardQueueScopes(offset,25)}),'补发配置作用域已重新读取，处置表单保持。');}
  function audits(offset=0) {return run(async()=>({auditPage:await client.forwardQueueDispositions(offset,25)}));}
  function select(item) {update({selected:item.scope,records:null,form:null,restore:null,revision:'',channelId:''});setError('');}
  function begin(action) {
    try {update({form:beginQueueDisposition(action,scope,state.channelId),restore:null});setError('');}
    catch (failure) {setError(failure.message);}
  }
  function dispose(event) {
    event.preventDefault();let body;
    try {body=queueDispositionRequest(state.form,snapshot?.activeScope,scope,busy);}
    catch (failure) {setError(failure.message);return;}
    run(async()=>{
      const result=await client.disposeForwardQueue(body);
      update({form:null,records:null,lastDisposition:result.disposition});
      return {form:null,records:null,lastDisposition:result.disposition,scopePage:await client.forwardQueueScopes(state.scopePage.offset,25)};
    },body.action==='discardScope'?'旧配置补发记录已明确丢弃，处置与审计同事务提交。':'损坏队首已隔离并保留原件；仍计入容量，后续有效队首可继续补发。');
  }
  function previewRestore() {
    if (!/^[1-9][0-9]{0,18}$/.test(state.revision||'')) {setError('请输入历史配置修订号。');return;}
    run(async()=>({restore:{preview:await client.configurationRevision(state.revision),baselineDraft:draftRevision,confirmed:false}}));
  }
  function restore(event) {
    event.preventDefault();let body;
    try {body=queueRestoreRequest(state.restore?.preview,state.selected,state.restore?.baselineDraft,draftRevision,state.restore?.confirmed);}
    catch (failure) {setError(failure.message);return;}
    run(async()=>{
      const result=await client.restoreConfigurationDraft(body);
      onRestored(result);
      return {restore:null};
    },'历史配置已恢复为新草稿；尚未切换运行配置。请在配置管理校验并应用，完全相同的配置作用域才会补发。');
  }

  return <section className="panel management-section">
    <div className="panel-heading"><h2>补发队列维护</h2><span>{busy?'正在执行队列操作':'管理员明确处置'}</span></div>
    <p>按配置作用域查看和导出原始记录。恢复通过历史配置的新草稿、校验和应用完成；记录不会重绑到其他配置或归属。旧作用域整体丢弃不可撤销，损坏队首隔离保留原文。</p>
    <div className="management-row-actions"><button className="ghost-button" disabled={!writable} onClick={()=>scopes()}>读取配置作用域</button><button className="ghost-button" disabled={!writable} onClick={()=>audits()}>读取处置审计</button><button className="text-button" onClick={()=>onNavigate('settings')}>查看配置历史</button></div>
    {state.scopePage && <><div className="data-table-scroll"><table className="semantic-table management-table"><thead><tr><th>配置作用域</th><th>状态</th><th>记录 / 原文</th><th>人工隔离</th><th>创建时段</th><th>操作</th></tr></thead><tbody>{state.scopePage.items.map(item=><tr key={item.scope}><td><span className="mono">{item.scope}</span></td><td>{item.scope===snapshot?.activeScope?'当前运行配置':'旧配置保留'}</td><td>{show(item.count)} 条<small>{storageBytes(item.bytes)}</small></td><td>{show(item.isolatedCount)} 条</td><td>{show(item.oldestAt)}<small>{show(item.newestAt)}</small></td><td><button className="ghost-button" disabled={!writable} onClick={()=>select(item)}>查看作用域</button></td></tr>)}</tbody></table>{!state.scopePage.items.length&&<p>没有补发记录。</p>}</div><div className="management-pager"><span>共 {state.scopePage.total} 个作用域</span><button className="ghost-button" disabled={!writable||!state.scopePage.offset} onClick={()=>scopes(Math.max(0,state.scopePage.offset-25))}>上一页作用域</button><button className="ghost-button" disabled={!writable||state.scopePage.offset+25>=state.scopePage.total} onClick={()=>scopes(state.scopePage.offset+25)}>下一页作用域</button></div></>}
    {state.selected && <div className="management-channel-detail"><h3>选定补发作用域</h3><p className="mono">{state.selected}</p>{!scope&&<p role="alert">作用域已不在当前读取页。请重新读取并选择后再处置。</p>}
      <div className="management-row-actions"><button className="ghost-button" disabled={!writable} onClick={()=>run(async()=>({records:await client.forwardQueueRecords(state.selected,'0',25)}))}>读取原始记录</button><button className="ghost-button" disabled={!state.records||busy} onClick={()=>download(`forward-queue-${state.selected.slice(0,12)}.json`,state.records)}>导出当前页原始记录</button><button className="ghost-button" disabled={!writable||!state.records?.nextAfter} onClick={()=>run(async()=>({records:await client.forwardQueueRecords(state.selected,state.records.nextAfter,25)}))}>下一页原始记录</button></div>
      {state.records && <><p>当前页 {state.records.items.length} 条；分页不是全库一致性快照。原文校验仅表示封装与摘要，不代表目标引用或运行模型有效。</p><div className="data-table-scroll"><table className="semantic-table management-table"><thead><tr><th>记录 / 通道</th><th>原文状态</th><th>大小 / 重试</th><th>时间 / 错误</th><th>详情</th></tr></thead><tbody>{state.records.items.map(item=><tr key={item.id}><td>{item.id}<small>{item.channelId}</small></td><td>{item.isolated?'人工隔离':item.valid?'摘要及封装有效':'损坏'}{item.head&&<small>目标队首</small>}{item.exportTruncated&&<small>原文导出截断，须离线备份核查</small>}</td><td>{storageBytes(item.bytes)}<small>重试 {show(item.attempts)} 次</small></td><td>{item.storedAt}<small>{show(item.lastError)}</small></td><td><details><summary>查看原始记录</summary><pre>{JSON.stringify(item,null,2)}</pre></details></td></tr>)}</tbody></table></div></>}
      <h4>管理员处置</h4><div className="management-row-actions"><button className="ghost-button" disabled={!writable||!scope||scope.scope===snapshot?.activeScope||Boolean(state.form)} onClick={()=>begin('discardScope')}>预览丢弃旧配置全部记录</button><label className="setting-field"><span>损坏队首目标通道</span><input maxLength={128} value={state.channelId||''} disabled={!writable||Boolean(state.form)} onChange={event=>update({channelId:event.target.value})}/></label><button className="ghost-button" disabled={!writable||!scope||Boolean(state.form)} onClick={()=>begin('quarantineHead')}>预览隔离损坏队首</button></div>
      {state.form && <form onSubmit={dispose}><p>动作：{state.form.action==='discardScope'?'丢弃此旧配置的全部记录':'隔离目标通道的损坏队首并保留原文'}。当前预览作用域共有 {state.form.count} 条、{storageBytes(state.form.bytes)}；提交时再次核对内容水位及运行保护。</p><label className="setting-field"><span>处置原因</span><input value={state.form.reason} maxLength={256} required disabled={!writable} onChange={event=>update({form:{...state.form,reason:event.target.value}})}/></label><label className="setting-field"><span><input type="checkbox" checked={state.form.confirmed} disabled={!writable} onChange={event=>update({form:{...state.form,confirmed:event.target.checked}})}/> 我已核对原始记录和处置范围，确认执行上述动作</span></label><div className="management-row-actions"><button className="primary-button" disabled={!writable||!state.form.confirmed} type="submit">确认执行队列处置</button><button className="ghost-button" disabled={busy} type="button" onClick={()=>update({form:null})}>关闭队列处置表单</button></div></form>}
      <h4>恢复匹配的历史配置</h4><p>填写配置历史中的修订号，服务器返回配置作用域供核对。恢复只创建新草稿，原运行工程继续运行。</p><label className="setting-field"><span>历史配置修订号</span><input inputMode="numeric" value={state.revision||''} disabled={!writable} onChange={event=>update({revision:event.target.value,restore:null})}/></label><button className="ghost-button" disabled={!writable||restoreDisabled} onClick={previewRestore}>读取历史配置预览</button>
      {state.restore && <form onSubmit={restore}><p>历史修订 {state.restore.preview.revision} · 配置作用域 <span className="mono">{state.restore.preview.forwardScope}</span></p>{state.restore.preview.forwardScope!==state.selected&&<p role="alert">历史配置与此补发作用域不匹配，恢复已禁止。</p>}<details><summary>查看完整历史工程</summary><pre>{JSON.stringify(state.restore.preview.project,null,2)}</pre></details><label className="setting-field"><span><input type="checkbox" checked={state.restore.confirmed} disabled={!writable||restoreDisabled} onChange={event=>update({restore:{...state.restore,confirmed:event.target.checked}})}/> 确认以此历史配置替换当前草稿，随后重新校验并应用</span></label><button className="primary-button" disabled={!writable||restoreDisabled||!state.restore.confirmed||state.restore.preview.forwardScope!==state.selected} type="submit">恢复历史配置为新草稿</button></form>}
    </div>}
    {state.lastDisposition && <p role="status">最近处置审计 {state.lastDisposition.id} · {state.lastDisposition.time} · {state.lastDisposition.reason}</p>}
    {state.auditPage && <><h3>队列专用处置审计</h3><p>保存在对应归属的补发库，和处置同事务提交。</p><div className="data-table-scroll"><table className="semantic-table management-table"><thead><tr><th>审计 / 时间</th><th>动作 / 作用域</th><th>记录 / 原因</th><th>操作者 / 追踪</th></tr></thead><tbody>{state.auditPage.items.map(item=><tr key={item.id}><td>{item.id}<small>{item.time}</small></td><td>{item.action}<small className="mono">{item.scope}</small></td><td>{item.records} 条<small>{item.reason}</small></td><td>{item.actor}<small>{item.traceId}</small></td></tr>)}</tbody></table></div><div className="management-pager"><span>共 {state.auditPage.total} 条处置审计</span><button className="ghost-button" disabled={!writable||!state.auditPage.offset} onClick={()=>audits(Math.max(0,state.auditPage.offset-25))}>上一页处置审计</button><button className="ghost-button" disabled={!writable||state.auditPage.offset+25>=state.auditPage.total} onClick={()=>audits(state.auditPage.offset+25)}>下一页处置审计</button></div></>}
    {error&&<p role="alert">{error}</p>}
  </section>;
}
