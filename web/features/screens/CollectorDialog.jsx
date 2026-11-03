import React,{useMemo,useState} from 'react';
import {generateCollectorPack,sampleCollectorRows,parseCollectorCsv,collectorCsvHeader} from './collector-generator.mjs';
import {SceneSvg} from './SceneSvg.jsx';
import {collectorElements,elementReferences} from './collector.mjs';
import './collector.css';
export function CollectorDialog({projectId,busy,pending,saveError='',onReconcile,onSave,onClose}){
  const [station,setStation]=useState(''),[prefix,setPrefix]=useState(`collector-${crypto.randomUUID().slice(0,8)}`),[rows,setRows]=useState(sampleCollectorRows),[source,setSource]=useState('sample'),[error,setError]=useState(''),[page,setPage]=useState(0),[csv,setCsv]=useState(collectorCsvHeader+'\n');
  const generated=useMemo(()=>{try{return {pack:generateCollectorPack({projectId,prefix,stationName:station||'站名待填写',rows,source})};}catch(e){return {error:e.message};}},[projectId,prefix,station,rows,source]);
  const pack=generated.pack,scene=pack?.scenes[Math.min(page,pack.scenes.length-1)];
  const budget=useMemo(()=>{
    if(!scene)return null;
    const byId=new Map(scene.elements.map(e=>[e.id,e]));
    return {overview:elementReferences(collectorElements(scene)).length,
      detail:Math.max(...scene.collector.devices.map(d=>elementReferences(d.detailElementIds.map(id=>byId.get(id)).filter(Boolean)).length)),
      combined:Math.max(...scene.collector.devices.map(d=>elementReferences(collectorElements(scene,d.key)).length))};
  },[scene]);
  const edit=(index,key,value)=>setRows(previous=>previous.map((r,i)=>i===index?{...r,[key]:value}:r));
  return <div className="sc-dialog-backdrop"><section className="collector-dialog" role="dialog" aria-modal="true" aria-label="生成集电线路接线图"><header><h2>生成集电线路接线图</h2><button disabled={busy} onClick={onClose}>关闭</button></header>
    {pending&&<p role="alert">原保存结果待核验。<button disabled={busy} onClick={onReconcile}>核查原保存操作</button></p>}
    <p>按线路顺序生成上下两行，每行最多16台。设备、点位与分合含义须按工程资料配置。</p>
    <fieldset disabled={busy||!!pending}><label>站名<input value={station} maxLength={96} onChange={e=>setStation(e.target.value)}/></label><label>新画面前缀<input value={prefix} maxLength={44} onChange={e=>setPrefix(e.target.value)}/></label><label>用途<select value={source} onChange={e=>setSource(e.target.value)}><option value="sample">隔离样板（禁止发布）</option><option value="configured">工程草稿（发布前检查完整性）</option></select></label></fieldset>
    <div className="collector-config-grid"><div className="collector-config-table"><table><thead><tr><th>编号</th><th>线路</th><th>分支箱</th><th>设备ID</th><th>组件</th></tr></thead><tbody>{rows.map((r,i)=><tr key={r.key}>{['code','line','branchBox','equipmentId'].map(k=><td key={k}><input aria-label={`${r.key} ${k}`} value={r[k]} disabled={busy||!!pending} onChange={e=>edit(i,k,e.target.value)}/></td>)}<td><select value={r.variant} disabled={busy||!!pending} onChange={e=>edit(i,'variant',e.target.value)}><option value="dual">双支路</option><option value="single">单支路</option></select></td></tr>)}</tbody></table></div>
    <div className="collector-preview">{scene&&<SceneSvg scene={scene} zoom={.35} hideNavigation/>}<nav>{pack?.scenes.map((s,i)=><button key={s.screenId} aria-pressed={page===i} onClick={()=>setPage(i)}>{i+1}</button>)}</nav></div></div>
    <details><summary>CSV设备清单与点位映射</summary><p>同设备多行分别配置角色：isolator、lv1、lv2、out1、out2、voltage、current、activePower、reactivePower。角色不适用填 notApplicable=true；状态角色明确填写 openValue / closedValue，单点填写0/1或false/true，双点填写off/on；未填不猜测。</p><input type="file" accept=".csv,text/csv" disabled={busy||!!pending} onChange={async e=>{try{const file=e.target.files[0];if(!file)return;if(file.size>1048576)throw new Error('CSV最多1MiB');setCsv(await file.text());}catch(err){setError(err.message);}}}/><textarea aria-label="设备与点位CSV" value={csv} onChange={e=>setCsv(e.target.value)} disabled={busy||!!pending}/><button disabled={busy||!!pending} onClick={()=>{try{setRows(parseCollectorCsv(csv));setPage(0);setError('');}catch(e){setError(e.message);}}}>读取CSV预览</button></details>
    <p role={error||saveError||generated.error?'alert':'status'}>{error||saveError||generated.error||`${rows.length}台设备 · ${pack.scenes.length}张画面 · 当前图总览${budget.overview}/256点 · 单设备详情最多${budget.detail}/32点 · 合并去重最多${budget.combined}/288点 · ${pack.issues.length}项发布前待处理`}</p>
    {pack?.issues.length>0&&<details><summary>查看必需配置缺项</summary><ul>{pack.issues.slice(0,100).map((issue,i)=><li key={i}>{issue}</li>)}</ul>{pack.issues.length>100&&<p>仅展示前100项；所有缺项均需在发布前解决。</p>}</details>}
    <footer><span>保存后仍为草稿，可继续调整图元和绑定。</span><button disabled={busy||!!pending||!pack||!station.trim()} onClick={()=>onSave(pack)}>保存整套草稿</button></footer>
  </section></div>;
}
