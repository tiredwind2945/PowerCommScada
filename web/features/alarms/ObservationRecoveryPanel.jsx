import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createScadaRequester,ScadaApiError} from '../../shared/http/scada-http.mjs';
import {validId} from './model.mjs';
import {compatibleObservationBoundaries,validObservationBoundary,validObservationReport,validObservationInstallation} from './observation-recovery.mjs';
export {compatibleObservationBoundaries} from './observation-recovery.mjs';
const base='/api/v1/alarms/observation-recovery/';
export function ObservationRecoveryPanel({context,projectId,nodes=[]}){
  const [nodeId,setNodeId]=useState(''),[rows,setRows]=useState([]),[next,setNext]=useState(''),[startId,setStart]=useState(''),[endId,setEnd]=useState(''),[report,setReport]=useState(null),[installed,setInstalled]=useState(null),[busy,setBusy]=useState(false),[message,setMessage]=useState('选择节点，读取已持久化的恢复边界。'),[pending,setPending]=useState(null);
  const callbacks=useRef(context);callbacks.current=context;const abort=useRef(null),serial=useRef(0),request=useMemo(()=>createScadaRequester(),[]);
  const storageKey=`powercomm.observation-recovery:${context.actorUserId||''}:${projectId}`;
  useEffect(()=>{let old=null;try{old=JSON.parse(sessionStorage.getItem(storageKey)||'null');}catch{}setPending(old&&old.projectId===projectId&&old.actorUserId===context.actorUserId&&validId(old.operationId)&&validId(old.nodeId)&&['prepare','install'].includes(old.phase)&&(old.phase==='prepare'||validId(old.installationId))?old:null);setRows([]);setReport(null);setInstalled(null);setBusy(false);return()=>{++serial.current;abort.current?.abort();};},[storageKey,context.visible]);
  const first=rows.find(row=>row.boundaryId===startId),last=rows.find(row=>row.boundaryId===endId),compatible=compatibleObservationBoundaries(first,last);
  function begin(){abort.current?.abort();abort.current=new AbortController();setBusy(true);return ++serial.current;}
  function fail(error){setMessage(error.message);if(error.status===401)callbacks.current.onSessionExpired?.();if([401,403,409].includes(error.status)){setRows([]);setReport(null);setInstalled(null);}}
  function saveReference(value){const reference={projectId,actorUserId:context.actorUserId,...value};if(!validId(reference.actorUserId))throw new Error('操作者身份尚未就绪。');const encoded=JSON.stringify(reference);sessionStorage.setItem(storageKey,encoded);if(sessionStorage.getItem(storageKey)!==encoded)throw new Error('无法保留原操作号。');setPending(reference);return reference;}
  function clearReference(){sessionStorage.removeItem(storageKey);setPending(null);}
  function scoped(body){if(![1,2].includes(body?.schemaVersion)||body.projectId!==projectId)throw new ScadaApiError(502,'恢复响应范围无法核验。');return body;}
  async function load(more=false){if(!validId(nodeId))return;const n=begin();try{const body=scoped(await request(`${base}boundaries?${new URLSearchParams({projectId,nodeId,limit:'100',...(more&&next?{afterBoundaryId:next}:{})})}`,{signal:abort.current.signal}));if(n!==serial.current)return;if(body.nodeId!==nodeId||!Array.isArray(body.boundaries)||body.boundaries.length>100)throw new ScadaApiError(502,'恢复边界格式无效。');
      for(const row of body.boundaries)if(!validObservationBoundary(row))throw new ScadaApiError(502,'恢复边界、计时策略或精确位置无效。');
      setRows(old=>more?[...old,...body.boundaries].slice(-200):body.boundaries);setNext(body.nextAfterBoundaryId||'');setReport(null);setInstalled(null);setMessage('仅相同观测流、捕获代次、单调时钟和规则修订的连续区间可以配对。');
    }catch(error){if(n===serial.current)fail(error);}finally{if(n===serial.current)setBusy(false);}}
  async function mutate(phase,reuse=false){if(phase==='prepare'&&!compatible||pending&&!reuse||!projectId)return;const n=begin();let reference;
    try{reference=reuse?pending:saveReference({phase,nodeId,operationId:phase==='prepare'?crypto.randomUUID():report.operationId,...(phase==='install'?{installationId:crypto.randomUUID()}:{})});
      const body=scoped(await request(base+phase,{method:'POST',signal:abort.current.signal,headers:{'Content-Type':'application/json','X-CSRF-Token':context.csrfToken},body:JSON.stringify({schemaVersion:1,projectId,nodeId:reference.nodeId,operationId:reference.operationId,...(phase==='prepare'?{startBoundaryId:startId,endBoundaryId:endId}:{installationId:reference.installationId})})}));
      if(n!==serial.current)return;if(body.operationId!==reference.operationId||body.nodeId!==reference.nodeId||phase==='install'&&body.installationId!==reference.installationId)throw new ScadaApiError(502,'恢复原操作凭证无法匹配。');
      if(phase==='prepare'&&!validObservationReport(body))throw new ScadaApiError(502,'恢复报告的计时证据或完整性无法核验。');
      if(phase==='install'&&!validObservationInstallation(body))throw new ScadaApiError(502,'恢复安装的持久完成位置无法核验，请保留原安装号。');
      if(phase==='prepare'||body.targetCommitted)clearReference();if(phase==='prepare'){setReport(body);setInstalled(null);setMessage(body.candidateComplete?'隔离候选已保存。安装还需核验当前运行终点和授权。':'隔离报告已保存，请处理明确缺口。');}
      else{setInstalled(body);setMessage(body.targetCommitted?'持久消费者位置和运行装载均已核验；当前状态仍等待新可信快照。':'已取得持久收据，运行装载仍待核验。');}
    }catch(error){if(n===serial.current){if([400,409].includes(error.status)&&reference)clearReference();fail(error);}}
    finally{if(n===serial.current)setBusy(false);}}
  async function resolve(){if(!pending)return;const n=begin();try{const part=pending.phase==='prepare'?'operation':'installation',id=pending.phase==='prepare'?'operationId':'installationId';const body=scoped(await request(`${base}${part}?${new URLSearchParams({projectId,[id]:pending[id]})}`,{signal:abort.current.signal}));if(n!==serial.current)return;if(body.operationId!==pending.operationId||body.nodeId!==pending.nodeId||pending.phase==='install'&&body.installationId!==pending.installationId)throw new ScadaApiError(502,'原操作查询不匹配。');if(pending.phase==='prepare'){if(!validObservationReport(body))throw new ScadaApiError(502,'原恢复报告无法核验。');setReport(body);clearReference();}else{if(!validObservationInstallation(body))throw new ScadaApiError(502,'原安装完成位置无法核验。');setInstalled(body);if(body.targetCommitted){clearReference();setMessage('原安装完成位置和运行装载已经核验。');}else setMessage('SQL 已保存；请使用原安装号核验并完成运行装载。');}}
    catch(error){if(n===serial.current)fail(error);}finally{if(n===serial.current)setBusy(false);}}
  if(!context.visible||!projectId)return null;
  return <>
    <p className="pc-alarm-tool-note">按原发布规则和计时策略重建连续观测区间。延时、静默、组合与连接规则需要完整的单调时钟、来源有效性和检查点证据。缺失部分保持未知并阻止安装。隔离过程不发送声音、通知或设备命令。</p>
    {pending ? <section className="pc-alarm-tool-result" aria-label="原恢复操作">
      <p role="alert">结果待查证 · 原操作 {pending.operationId}{pending.installationId&&` / 安装 ${pending.installationId}`}</p>
      <div className="pc-alarm-actions">
        <button className="pc-control pc-control--primary" type="button" disabled={busy} onClick={resolve}>查询原恢复操作</button>
        {pending.phase==='install'&&installed?.sqlCommitted&&<button className="pc-control" type="button" disabled={busy} onClick={()=>mutate('install',true)}>使用原安装号完成装载</button>}
      </div>
    </section> : <>
      <form className="pc-alarm-tool-form" onSubmit={event=>{event.preventDefault();void load();}}>
        <label>Forward 节点<input list="observation-recovery-nodes" value={nodeId} maxLength={64} disabled={busy} onChange={event=>{setNodeId(event.target.value);setRows([]);setReport(null);setInstalled(null);}}/></label>
        <datalist id="observation-recovery-nodes">{nodes.filter(validId).map(id=><option key={id} value={id}/>)}</datalist>
        <button className="pc-control pc-control--primary" type="submit" disabled={busy||!validId(nodeId)}>读取持久恢复边界</button>
        {next&&<button className="pc-control" type="button" disabled={busy} onClick={()=>load(true)}>读取下一批边界</button>}
      </form>
      <form className="pc-alarm-tool-form pc-alarm-tool-followup" onSubmit={event=>{event.preventDefault();void mutate('prepare');}}>
        <label>起始边界
          <select value={startId} disabled={busy||!rows.length} onChange={event=>{setStart(event.target.value);setReport(null);}}>
            <option value="">选择起点</option>{rows.map(row=><option key={row.boundaryId} value={row.boundaryId}>{row.boundaryId} · 原始位置 {row.nextSequence}{row.timingPolicy?' · 单调计时':''}{row.timingPolicy&&!row.monoBound?' · 未封存':''}</option>)}
          </select>
        </label>
        <label>结束边界
          <select value={endId} disabled={busy||!first} onChange={event=>{setEnd(event.target.value);setReport(null);}}>
            <option value="">选择终点</option>{rows.map(row=><option key={row.boundaryId} value={row.boundaryId} disabled={!compatibleObservationBoundaries(first,row)}>{row.boundaryId} · 原始位置 {row.nextSequence}</option>)}
          </select>
        </label>
        <button className="pc-control" type="submit" disabled={busy||!compatible}>生成隔离恢复候选</button>
      </form>
    </>}
    <p className="pc-alarm-tool-status" role="status">{message}</p>
    {report&&<section className="pc-alarm-tool-result" aria-label="完整观测隔离恢复报告">
      <h3>{report.candidateComplete?'候选完整，等待安装核验':'存在阻断，不能安装'}</h3>
      <p>原始区间 [{report.fromSequence}, {report.throughSequence}) · {report.states?.length||0} 条规则状态 · {report.transitions?.length||0} 条隔离转换</p>
      {report.timingPolicy&&<p>单调计时证据 · 已确定 {report.knownRuleCount} 条 · 未知 {report.indeterminateRuleCount} 条</p>}
      {report.blockers?.length>0&&<ul>{report.blockers.map((item,index)=><li key={index}>{typeof item==='string'?item:JSON.stringify(item)}</li>)}</ul>}
      <button className="pc-control" type="button" disabled={busy||!!pending||!report.candidateComplete} onClick={()=>mutate('install')}>授权安装已核对的候选状态</button>
    </section>}
    {installed&&<section className="pc-alarm-tool-result" aria-label="告警恢复安装收据">
      <h3>{installed.targetCommitted?'安装完成位置已持久确认':installed.sqlCommitted?'SQL 已提交，运行装载待核验':'安装未确认'}</h3>
      <p>消费者下个位置 {installed.consumerNextSequence} · 水位版本 {installed.consumerRowVersion} · {installed.liveCurrent?'当前状态有效':'等待新可信快照'}</p>
      {installed.schemaVersion===2&&<p>安装追平至位置 {installed.installedThroughSequence}，包含固定终点后的 {installed.coveredTailInputCount} 条完整观测。</p>}
    </section>}
  </>;
}
