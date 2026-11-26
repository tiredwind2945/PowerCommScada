import React,{useEffect,useMemo,useRef,useState} from 'react';
import {PencilSimple,DownloadSimple,UploadSimple,X} from '@phosphor-icons/react';
import {Tooltip,IconButton,HelpTooltip} from '../../../shared/ui/Tooltip.jsx';
import {createSetupClient} from './../../project/setup-client.mjs';
import {createConfigurationWorkflow} from '../../project/configuration-lifecycle.mjs';
import {createEngineeringSetupCommands,engineeringSetupFields} from '../../project/engineering-setup-commands.mjs';
import {createEquipmentClient} from '../../equipment/client.mjs';
import {auxiliaryMappingLimits,runtimeRows,runtimeCsv,importRuntimeCsv,suggestRuntimeMappings,runtimeMappingsHaveDuplicateAddresses} from './auxiliary-runtime.mjs';
import {PointRecognitionPanel} from './../../point-recognition/PointRecognitionPanel.jsx';
import '../../../shared/ui/engineering-task.css';

export function AuxiliaryRuntime({context,state,onSaved,onPendingChange}){
 const [recognitionRecords,setRecognitionRecords]=useState([]);
 const [open,setOpen]=useState(false),[busy,setBusy]=useState(false),[dirty,setDirty]=useState(false),[unknown,setUnknown]=useState(false),[message,setMessage]=useState(''),[rows,setRows]=useState([]),[sources,setSources]=useState([]),[purpose,setPurpose]=useState('field'),[confirmed,setConfirmed]=useState(false),[issues,setIssues]=useState([]);
 const alive=useRef(true),working=useRef(false),callbacks=useRef(context);callbacks.current=context;
 useEffect(()=>{alive.current=true;return()=>{alive.current=false;};},[]);
 useEffect(()=>{onPendingChange?.(busy||dirty||unknown);},[busy,dirty,unknown]);
 const isCurrent=()=>alive.current&&callbacks.current.projectId===context.projectId&&callbacks.current.revisionId===context.revisionId&&callbacks.current.epoch===context.epoch&&callbacks.current.actorUserId===context.actorUserId;
 const client=useMemo(()=>context.setupClient||createSetupClient({...context,isCurrent}),[context.setupClient,context.projectId,context.revisionId,context.csrfToken,context.epoch,context.actorUserId]);
 const commands=()=>createEngineeringSetupCommands({client,isCurrent});
 const syncPending=()=>{try{setUnknown(!!client.pendingOperation());}catch(e){setUnknown(true);setMessage(e.message);}};
 useEffect(()=>{syncPending();window.addEventListener('storage',syncPending);return()=>window.removeEventListener('storage',syncPending);},[client]);
 function error(e){if(!isCurrent())return;setMessage(e.message);if(e.operationId)setUnknown(true);if(e.status===401)context.onSessionExpired?.();}
 async function begin(){if(working.current)return;working.current=true;setBusy(true);setMessage('正在读取监测点与节点目录…');
  try{if(client.pendingOperation()){syncPending();return;}const s=await client.read(context.revisionId);const [plan,equipment]=await Promise.all([client.plan({...engineeringSetupFields(s),stage:'runtime'}),createEquipmentClient(context).draft()]);if(!isCurrent())return;
   setRecognitionRecords(plan.auxiliaryAnalysis.records);setRows(suggestRuntimeMappings(runtimeRows(plan.auxiliaryAnalysis.records,equipment.directory,s.setup.auxiliaryDraft.runtime?.mappings),plan.auxiliaryAnalysis.records,plan.files||[],s.setup.sources,s.setup.auxiliaryDraft.runtime?.mappings));setSources(s.setup.sources.map(source=>({...source,nodeId:source.nodeId||(s.nodeIds.length===1?s.nodeIds[0]:''),port:source.port||2404,commonAddress:source.commonAddress||1})));setPurpose(s.setup.auxiliaryDraft.runtime?.purpose||'field');setConfirmed(false);setIssues([]);setUnknown(false);setDirty(false);setOpen(true);setMessage('');
  }catch(e){error(e);}finally{working.current=false;if(isCurrent())setBusy(false);}
 }
 const change=()=>{setDirty(true);setConfirmed(false);setIssues([]);};
 function sourceEdit(i,key,value){setSources(values=>values.map((s,j)=>i===j?{...s,[key]:value}:s));change();}
 function download(){const url=URL.createObjectURL(new Blob([runtimeCsv(rows)],{type:'text/csv;charset=utf-8'}));const a=document.createElement('a');a.href=url;a.download='采集地址映射.csv';a.click();setTimeout(()=>URL.revokeObjectURL(url),1000);}
 async function upload(file){if(!file)return;try{if(file.size>auxiliaryMappingLimits.bytes)throw Error('CSV 不得超过 8 MiB。');const text=new TextDecoder('utf-8',{fatal:true}).decode(await file.arrayBuffer());setRows(importRuntimeCsv(text,rows));change();setMessage('地址映射已读取，尚未保存或发布。');}catch(e){error(e);}}
 async function generate(){if(working.current||unknown)return;working.current=true;setBusy(true);setIssues([]);setMessage('正在校验地址、类型和现有绑定…');
  try{
   const shared=commands(),workflow=createConfigurationWorkflow({isCurrent,
    saveDraft:async()=>{
     const latest=await client.read(context.revisionId);if(latest.revisionRowVersion!==state.revisionRowVersion)throw Error('工程已被修改，请重新读取后再编辑采集配置。');
     const {generatedTemplateVersion,...input}=structuredClone(latest.setup);input.sources=sources;input.auxiliaryDraft.runtime={schemaVersion:1,purpose,confirmed,mappings:rows.map(r=>r.mapping)};
     const saved=await shared.save(latest,input);setDirty(false);return saved.state;
    },prepareDraft:saved=>shared.prepare(saved),
   });
   const {prepared}=await workflow.run(undefined,{publish:false}),result=prepared.draft;setIssues(prepared.plan.issues);await onSaved(result);
   if(!isCurrent())return;
   if(!prepared.ready){setMessage(`采集资料已保存，仍有 ${prepared.plan.issueCount} 项需要处理。`);return;}
   setOpen(false);setMessage(`采集配置已生成：${result.channelCount} 条通道、${result.pointCount} 个逻辑点。可以检查并发布。`);
  }catch(e){error(e);}finally{working.current=false;if(isCurrent()){setBusy(false);syncPending();callbacks.current.onRecoveryChanged?.();}}
 }
 async function recover(){
  if(working.current)return;working.current=true;setBusy(true);
  try{const result=await commands().recover();if(result)await onSaved(result.state);if(!isCurrent())return;setUnknown(false);setDirty(false);setOpen(false);setMessage('原操作回执和当前草稿已核验，请重新打开采集映射继续配置。');}
  catch(e){error(e);}finally{working.current=false;if(isCurrent()){setBusy(false);syncPending();callbacks.current.onRecoveryChanged?.();}}
 }
 const disabled=busy||context.locked||unknown,duplicateAddresses=runtimeMappingsHaveDuplicateAddresses(rows),complete=!duplicateAddresses&&rows.length>0&&rows.every(r=>Number.isInteger(r.mapping.ioa)&&Number.isInteger(r.mapping.typeId));
 const runtime=state.setup.auxiliaryDraft.runtime;
 return <section className="pc-task-page" aria-label="采集运行配置"><div className="pc-task-toolbar"><h2 className="pc-task-page-name">采集运行配置</h2><p>{state.channelCount?`${state.channelCount} 条采集通道 · ${state.pointCount} 个逻辑点及设备绑定`:'采集配置待补齐 · 生成通道与逻辑点后才可发布'}</p><IconButton label={state.channelCount?'编辑采集配置':'补齐采集配置'} help={disabled?'当前操作未完成或结果待核验，请先完成核查':'编辑采集节点、连接和地址映射'} icon={<PencilSimple size={18}/>} disabled={disabled} onClick={()=>void begin()}/></div>
  {runtime?.purpose==='simulation'&&<p className="pc-task-feedback">隔离模拟评审 · 非现场参数</p>}
  {message&&<p className="pc-task-feedback" role="status">{message}</p>}
  {open&&<><fieldset disabled={disabled}>
   <section className="pc-task-section"><div className="pc-task-heading"><h3>采集连接</h3></div><div className="pc-task-grid"><label className="pc-field">配置用途<select value={purpose} onChange={e=>{setPurpose(e.target.value);change();}}><option value="field">现场配置</option><option value="simulation">隔离模拟评审（仅回环地址）</option></select></label></div>
   {sources.map((s,i)=><div className="pc-task-entity" key={s.channelId}><div className="pc-task-subheading"><h3>{s.name}</h3><span>IEC 60870-5-104</span></div><div className="pc-task-grid"><label className="pc-field">采集节点<select value={s.nodeId} onChange={e=>sourceEdit(i,'nodeId',e.target.value)}><option value="">请选择登记节点</option>{state.nodeIds.map(n=><option key={n}>{n}</option>)}</select></label><label className="pc-field">装置 IP 地址<input value={s.remoteAddress} onChange={e=>sourceEdit(i,'remoteAddress',e.target.value)}/></label></div><details className="pc-task-details"><summary>协议高级参数</summary><div className="pc-task-grid"><label className="pc-field">端口<input type="number" min="1" max="65535" value={s.port} onChange={e=>sourceEdit(i,'port',Number(e.target.value))}/></label><label className="pc-field">公共地址<input type="number" min="1" max="65534" value={s.commonAddress} onChange={e=>sourceEdit(i,'commonAddress',Number(e.target.value))}/></label><label className="pc-field">装置时区<input value={s.stationTimeZone} onChange={e=>sourceEdit(i,'stationTimeZone',e.target.value)}/></label></div></details></div>)}
   </section>
   <section className="pc-task-section"><div className="pc-task-heading"><div className="pc-heading-with-help"><h3>采集地址映射</h3><HelpTooltip label="采集地址映射说明" content="按明确表头预填地址和 ASDU 类型；原表只有序号时需补充映射。支持单点1/30、双点3/31、浮点模拟量13/36，测点编码保持绑定身份；遥控、遥调原始行仅保留为资料。"/></div><span>{rows.length} 个监测点 · {complete?'地址映射完整':'地址映射待补充'}</span></div>
   <div className="pc-task-inline-actions"><IconButton label="下载地址映射模板" icon={<DownloadSimple size={18}/>} help="下载完整地址映射，核对IOA、ASDU类型和单位后重新导入。" onClick={download}/><label className="pc-control pc-control--icon pc-task-file-action"><UploadSimple size={18} aria-hidden="true"/><Tooltip className="pc-task-file-trigger" content="导入填写后的CSV，保留当前测点绑定；最多8 MiB，UTF-8编码。"><input type="file" aria-label="导入填写后的 CSV" accept=".csv" onChange={e=>{void upload(e.target.files[0]);e.target.value='';}}/></Tooltip></label></div>
   {duplicateAddresses&&<p className="pc-task-feedback pc-task-feedback--error" role="alert">同一采集来源存在重复 IOA，请导出映射并核对后重新导入。</p>}
   {rows.length>0&&<details className="pc-task-details"><summary>查看地址候选（前 20 项）</summary><div className="pc-task-table"><table><thead><tr><th>测点</th><th>IOA</th><th>ASDU 类型</th><th>单位</th></tr></thead><tbody>{rows.slice(0,20).map(r=><tr key={r.mapping.slotId}><td>{r.name}</td><td>{r.mapping.ioa??'待补充'}</td><td>{r.mapping.typeId??'待补充'}</td><td>{r.mapping.unit||'—'}</td></tr>)}</tbody></table></div>{rows.length>20&&<p className="pc-task-note">下载地址映射模板可核对全部 {rows.length} 项。</p>}</details>}

   <label className="pc-task-check"><input type="checkbox" checked={confirmed} onChange={e=>{setConfirmed(e.target.checked);setDirty(true);}}/> 已核对采集连接及全部地址、类型和单位{purpose==='simulation'?'，确认这是隔离模拟配置':''}</label></section></fieldset>
   {issues.length>0&&<ul className="pc-task-feedback pc-task-feedback--error">{issues.slice(0,12).map((issue,i)=><li key={i}>{issue.message}</li>)}</ul>}
   <PointRecognitionPanel records={recognitionRecords}/>
   <div className="pc-task-actions"><div><IconButton label="关闭" icon={<X size={18}/>} disabled={busy} onClick={()=>{setOpen(false);setDirty(false);}}/></div><div><button className="pc-control pc-control--primary" disabled={disabled||!complete||!confirmed} onClick={()=>void generate()}>检查并生成采集配置</button></div></div></>}
  {unknown&&<div className="pc-task-feedback"><p>上次保存结果待核验，暂时不能继续编辑。</p><button className="pc-control pc-control--compact" disabled={busy} onClick={()=>void recover()}>重新读取并核验保存结果</button></div>}
 </section>;
}
