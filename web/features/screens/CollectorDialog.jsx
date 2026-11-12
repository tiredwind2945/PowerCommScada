import React,{useEffect,useMemo,useRef,useState} from 'react';
import {generateCollectorPack,parseCollectorCsv,collectorCsvHeader,collectorMetrics,collectorRoles} from './collector-generator.mjs';
import {findTransformerSymbols,collectorRowsFromSymbols} from './collector-image.mjs';
import {matchCollectorMeasurements} from './collector-match.mjs';
import {createScadaPointClient} from '../points/scada-client.mjs';
import {createEquipmentClient} from '../equipment/client.mjs';
import {newStableId} from '../equipment/model.mjs';
import {persistPendingEquipmentOperation,clearPendingEquipmentOperation,readPendingEquipmentOperation} from '../equipment/pending.mjs';
import {planCollectorEquipment} from './collector-equipment.mjs';
import {SceneSvg} from './SceneSvg.jsx';
import {collectorElements,elementReferences} from './collector.mjs';
import './collector.css';
export function CollectorDialog({projectId,revisionId,revisionVersion,csrfToken,actorUserId,screenClient,busy,pending,equipmentPending,saveError='',onReconcile,onReconcileEquipment,onEquipmentPending,onEquipmentSaved,onPreflight,onSave,onClose,embedded=false}){
  const [station,setStation]=useState(''),[prefix,setPrefix]=useState(`collector-${crypto.randomUUID().slice(0,8)}`),[rows,setRows]=useState(()=>[{key:'device-1',code:'设备1',codeNeedsConfirmation:true,line:'线路1',branchBox:'',equipmentId:'',variant:'single',bindings:{},notApplicable:[]}]),[source,setSource]=useState('configured'),[error,setError]=useState(''),[page,setPage]=useState(0),[csv,setCsv]=useState(collectorCsvHeader+'\n');
  const [imagePreview,setImagePreview]=useState(''),[imageMessage,setImageMessage]=useState(''),[imageBusy,setImageBusy]=useState(false);
  const [matchBusy,setMatchBusy]=useState(false),[matchMessage,setMatchMessage]=useState('');
  const [step,setStep]=useState(0);
  const pointClient=useMemo(()=>createScadaPointClient({projectId,csrfToken}),[projectId,csrfToken]);
  const equipmentContext=useMemo(()=>({projectId,revisionId,csrfToken,actorUserId}),[projectId,revisionId,csrfToken,actorUserId]);
  const equipmentClient=useMemo(()=>createEquipmentClient(equipmentContext),[equipmentContext]);
  const matchAbort=useRef(null);
  const autoBindings=useRef(new Set());
  useEffect(()=>()=>matchAbort.current?.abort(),[]);
  const imageRequest=useRef(0);
  const generated=useMemo(()=>{try{return {pack:generateCollectorPack({projectId,prefix,stationName:station||'站名待填写',rows,source})};}catch(e){return {error:e.message};}},[projectId,prefix,station,rows,source]);
  const pack=generated.pack,scene=pack?.scenes[Math.min(page,pack.scenes.length-1)];
  const budget=useMemo(()=>{
    if(!scene)return null;
    const byId=new Map(scene.elements.map(e=>[e.id,e]));
    return {overview:elementReferences(collectorElements(scene)).length,
      detail:Math.max(...scene.collector.devices.map(d=>elementReferences(d.detailElementIds.map(id=>byId.get(id)).filter(Boolean)).length)),
      combined:Math.max(...scene.collector.devices.map(d=>elementReferences(collectorElements(scene,d.key)).length))};
  },[scene]);
  const withoutAutoBindings=row=>({...row,bindings:Object.fromEntries(Object.entries(row.bindings||{}).filter(([role])=>!autoBindings.current.has(JSON.stringify([row.key,role]))))});
  const edit=(index,key,value)=>{setRows(previous=>previous.map((r,i)=>i===index?{...withoutAutoBindings(r),...(key==='code'?{equipmentId:'',bindings:{},codeNeedsConfirmation:false}:{}),[key]:value}:r));setMatchMessage('');};
  async function readImage(file){
    const serial=++imageRequest.current;setImageMessage('');setImagePreview('');
    if(!file)return;
    if(!['image/png','image/jpeg'].includes(file.type)||file.size>5*1024*1024){setImageMessage('请选择不超过 5 MiB 的 PNG 或 JPEG 图片。');return;}
    setImageBusy(true);
    try{
      const bitmap=await createImageBitmap(file);
      try{
        if(bitmap.width*bitmap.height>16000000||bitmap.width<20||bitmap.height<20)throw new Error('图片尺寸应在 20 像素以上、1600 万像素以内。');
        const scale=Math.min(1,1024/Math.max(bitmap.width,bitmap.height)),canvas=document.createElement('canvas');
        canvas.width=Math.max(20,Math.round(bitmap.width*scale));canvas.height=Math.max(20,Math.round(bitmap.height*scale));
        const context=canvas.getContext('2d',{willReadFrequently:true});context.fillStyle='white';context.fillRect(0,0,canvas.width,canvas.height);context.drawImage(bitmap,0,0,canvas.width,canvas.height);
        const symbols=findTransformerSymbols(context.getImageData(0,0,canvas.width,canvas.height));
        context.lineWidth=2;context.strokeStyle='#e34e27';context.font='bold 12px sans-serif';context.fillStyle='#c13817';
        symbols.forEach((s,i)=>{const halfWidth=s.radius*(s.variant==='dual'?1.8:1);context.strokeRect(s.x-halfWidth-3,s.y-s.radius*1.8-3,halfWidth*2+6,s.radius*3.6+6);context.fillText(String(i+1),s.x-halfWidth,s.y-s.radius*1.8-5);});
        if(serial!==imageRequest.current)return;
        setImagePreview(canvas.toDataURL('image/png'));
        if(symbols.length>32)setImageMessage(`识别到 ${symbols.length} 个疑似符号，超过单次 32 台上限；请裁剪图片后重新导入。原设备清单未改变。`);
        else if(symbols.length){autoBindings.current.clear();setRows(collectorRowsFromSymbols(symbols));setPage(0);setSource('configured');setError('');setMatchMessage('');setImageMessage(`识别到 ${symbols.length} 个疑似变压器符号，请对照原图增删、修改编号和线路。`);}
        else setImageMessage('没有识别到变压器符号；当前设备清单未改变。可以更换清晰图片或手动调整数量。');
      }finally{bitmap.close();}
    }catch(reason){if(serial===imageRequest.current)setImageMessage(reason.message||'图片无法读取，请更换图片。');}
    finally{if(serial===imageRequest.current)setImageBusy(false);}
  }
  function resizeRows(value){
    const count=Number(value);if(!Number.isInteger(count)||count<1||count>32)return;
    setRows(previous=>Array.from({length:count},(_,i)=>previous[i]||{key:`image-device-${crypto.randomUUID()}`,code:`设备${i+1}`,codeNeedsConfirmation:true,line:'线路1',branchBox:'',equipmentId:'',variant:'single',bindings:{},notApplicable:[]}));setPage(0);
  }
  async function readMatches(inputRows,signal){
      const definitions=new Map(),authorized=new Map(),codes=[...new Set(inputRows.filter(row=>!row.codeNeedsConfirmation).map(row=>row.code.trim()).filter(Boolean))];
      for(const code of codes){
        let after='',pages=0;
        do{const result=await pointClient.list(revisionId,{text:code,afterPointId:after},signal);
          if(result.revisionRowVersion!==revisionVersion)throw new Error('工程草稿已变化，请重新读取后匹配。');
          for(const point of result.points)definitions.set(point.id,point);
          after=result.nextAfterPointId||'';if(++pages>=5&&after)throw new Error(`“${code}”的点位过多，请细化设备编号后重试。`);
        }while(after);
        after='';pages=0;
        do{const result=await screenClient.points({search:code,afterPointId:after,signal});
          if(result.revisionRowVersion!==revisionVersion)throw new Error('工程草稿已变化，请重新读取后匹配。');
          for(const point of result.points)authorized.set(point.pointId,point);
          after=result.nextAfterPointId||'';if(++pages>=5&&after)throw new Error(`“${code}”的授权点位过多，请细化设备编号后重试。`);
        }while(after);
      }
      return matchCollectorMeasurements(station,inputRows,[...definitions.values()],[...authorized.values()]);
  }
  async function matchPoints(){
    if(!station.trim()||!revisionVersion||!revisionId||!screenClient){setMatchMessage('请先填写站名并读取当前工程草稿。');return;}
    if(rows.length>32){setMatchMessage('请按不超过 32 台分批匹配。');return;}
    const controller=new AbortController();matchAbort.current=controller;setMatchBusy(true);setMatchMessage('正在读取当前工程的授权点位…');
    try{
      const result=await readMatches(rows,controller.signal);
      for(const pair of result.added)autoBindings.current.add(JSON.stringify(pair));
      setRows(result.rows);setMatchMessage(`自动关联 ${result.matched} 个测量点。只匹配站名、设备编号、量测名称和单位均一致且来源唯一的模拟量；其他点需手动关联。`);
    }catch(reason){if(reason.name!=='AbortError')setMatchMessage(reason.message||'点位读取失败，未修改关联。');}
    finally{if(matchAbort.current===controller){matchAbort.current=null;setMatchBusy(false);}}
  }
  async function savePack(){
    if(!pack||!station.trim()||busy||matchBusy||imageBusy||pending||equipmentPending)return;
    try{onPreflight(pack);}catch(reason){setError(reason.message||'画面检查失败。');return;}
    if(source==='sample'){await onSave(pack);return;}
    setMatchBusy(true);setError('');setMatchMessage('正在创建或复用站点和装置…');
    let reference=null;
    try{
      const current=await equipmentClient.draft();
      if(current.revisionRowVersion!==revisionVersion)throw new Error('工程草稿已变化，请重新读取后再保存。');
      setMatchMessage('正在匹配已采集测量点…');
      const matched=await readMatches(rows);
      for(const pair of matched.added)autoBindings.current.add(JSON.stringify(pair));
      const plan=planCollectorEquipment(current.directory,station,matched.rows);
      const nextPack=generateCollectorPack({projectId,prefix,stationName:station.trim(),rows:plan.rows,source:'configured'});
      let version=revisionVersion;
      if(plan.changed){
        const operationId=newStableId('operation');
        if(!persistPendingEquipmentOperation(equipmentContext,operationId))throw new Error('无法记录设备保存操作，或已有未核验的操作。');
        reference={projectId,revisionId,actorUserId,operationId};onEquipmentPending(reference);
        let receipt;
        try{receipt=await equipmentClient.save(plan.directory,current.rowVersion,revisionVersion,operationId);}
        catch(reason){
          if([400,401,403,409,413,422].includes(reason.status)){
            clearPendingEquipmentOperation(equipmentContext,operationId);
            if(!readPendingEquipmentOperation(equipmentContext))onEquipmentPending(null);
            reference=null;
          }
          throw reason;
        }
        clearPendingEquipmentOperation(equipmentContext,operationId);
        if(readPendingEquipmentOperation(equipmentContext))throw new Error('设备已保存，但无法清除待核验操作，请先核查原操作。');
        reference=null;onEquipmentPending(null);version=receipt.revisionRowVersion;onEquipmentSaved(version,revisionVersion);
      }
      setRows(plan.rows);setMatchMessage(`设备目录已核对：新建 ${plan.created} 台，其余复用。正在保存画面草稿…`);
      await onSave(nextPack,version);
    }catch(reason){setError(reference?'设备保存结果待核验，请先核查原操作；画面尚未提交。':reason.message||'设备或画面保存失败。');}
    finally{setMatchBusy(false);}
  }
  const locked=busy||matchBusy||imageBusy||!!pending||!!equipmentPending;
  const steps=['导入图片','核对装置','关联采集点','预览与检查'];
  return <div className={embedded?'collector-inline':'sc-dialog-backdrop'}><section className="collector-dialog" role={embedded?'region':'dialog'} aria-modal={embedded?undefined:'true'} aria-label="从图片生成接线图"><header><div><h2>从图片生成接线图</h2><p>先配置采集点，再导入图片、核对装置并保存草稿。</p></div><button disabled={busy||matchBusy||imageBusy} onClick={onClose}>{embedded?'返回画面编辑':'关闭'}</button></header>
    {pending&&<p role="alert">原保存结果待核验。<button disabled={busy} onClick={onReconcile}>核查原保存操作</button></p>}
    {equipmentPending&&<p role="alert">设备保存结果待核验，画面尚未提交。<button disabled={busy||matchBusy} onClick={onReconcileEquipment}>核查原设备操作</button></p>}
    <nav className="collector-steps" aria-label="接线图配置步骤">{steps.map((label,index)=><button type="button" key={label} aria-current={step===index?'step':undefined} disabled={locked} onClick={()=>setStep(index)}><span>{index+1}</span>{label}</button>)}</nav>
    {step===0&&<>
    <section className="collector-image-import" aria-label="图片识别"><div className="collector-section-heading"><div><h3>1. 导入图片</h3><p>支持 PNG、JPEG，最大 5 MiB。图片仅在本地处理。</p></div><label className="collector-upload">选择图片<input type="file" accept="image/png,image/jpeg" disabled={busy||matchBusy||!!pending||!!equipmentPending||imageBusy} onChange={e=>void readImage(e.target.files?.[0])}/></label></div><p>识别双圆、三圆变压器符号；不识别文字、接线关系或点位。识别结果和模板连线需对照原图核对。</p>{imageBusy&&<p role="status">正在本地识别…</p>}{imageMessage&&<p role="status">{imageMessage}</p>}{imagePreview&&<img src={imagePreview} alt="图片识别结果，红框标记疑似装置"/>}</section>
    <p className="collector-step-note">也可不上传图片，在下一步手动填写装置或导入 CSV 清单。</p></>}
    {step===1&&<>
    <div className="collector-section-heading collector-review-heading"><div><h3>2. 核对装置</h3><p>填写站名和装置编号，调整数量及线路。每张图最多 32 台。</p></div><label>装置数量<input type="number" aria-label="装置数量" min="1" max="32" value={rows.length} disabled={busy||matchBusy||!!pending||!!equipmentPending||imageBusy} onChange={e=>resizeRows(e.target.value)}/></label></div>
    <fieldset disabled={busy||imageBusy||!!pending||!!equipmentPending||matchBusy}><label>站名<input value={station} maxLength={96} onChange={e=>{setRows(previous=>previous.map(r=>({...r,bindings:{},equipmentId:''})));setStation(e.target.value);setMatchMessage('');}}/></label></fieldset>
    <details className="collector-advanced"><summary>画面选项</summary><fieldset disabled={busy||imageBusy||!!pending||!!equipmentPending||matchBusy}><label>新画面前缀<input value={prefix} maxLength={44} onChange={e=>setPrefix(e.target.value)}/></label><label>用途<select value={source} onChange={e=>setSource(e.target.value)}><option value="sample">隔离样板（禁止发布）</option><option value="configured">工程草稿（发布前检查完整性）</option></select></label></fieldset></details>
    <div className="collector-review-grid">{imagePreview&&<aside className="collector-reference"><strong>参考图片</strong><img src={imagePreview} alt="识别参考图片，红框标记疑似装置"/></aside>}<div className="collector-config-table"><table><thead><tr><th>编号</th><th>线路</th><th>分支箱</th><th>组件</th><th>操作</th></tr></thead><tbody>{rows.map((r,i)=><tr key={r.key}>{['code','line','branchBox'].map(k=><td key={k}><input aria-label={`${r.key} ${k}`} value={r[k]} disabled={busy||matchBusy||imageBusy||!!pending||!!equipmentPending} onChange={e=>edit(i,k,e.target.value)}/>{k==='code'&&r.codeNeedsConfirmation&&<small className="collector-code-pending">待填写</small>}</td>)}<td><select value={r.variant} disabled={busy||matchBusy||imageBusy||!!pending||!!equipmentPending} onChange={e=>edit(i,'variant',e.target.value)}><option value="dual">双支路</option><option value="single">单支路</option></select></td><td><button type="button" aria-label={`移除${r.code}`} disabled={busy||imageBusy||matchBusy||!!pending||!!equipmentPending||rows.length<=1} onClick={()=>{setRows(previous=>previous.filter((_,index)=>index!==i));setPage(0);setMatchMessage('');}}>移除</button></td></tr>)}</tbody></table></div></div>
    <details><summary>CSV设备清单与点位映射</summary><p>同设备多行分别配置角色：isolator、lv1、lv2、out1、out2、voltage、current、activePower、reactivePower。角色不适用填 notApplicable=true；状态角色明确填写 openValue / closedValue，单点填写0/1或false/true，双点填写off/on；未填不猜测。</p><input type="file" accept=".csv,text/csv" disabled={busy||matchBusy||imageBusy||!!pending||!!equipmentPending} onChange={async e=>{try{const file=e.target.files[0];if(!file)return;if(file.size>1048576)throw new Error('CSV最多1MiB');setCsv(await file.text());}catch(err){setError(err.message);}}}/><textarea aria-label="设备与点位CSV" value={csv} onChange={e=>setCsv(e.target.value)} disabled={busy||matchBusy||imageBusy||!!pending||!!equipmentPending}/><button disabled={busy||matchBusy||imageBusy||!!pending||!!equipmentPending} onClick={()=>{try{const parsed=parseCollectorCsv(csv);autoBindings.current.clear();setRows(parsed);setMatchMessage('');setImageMessage('');setImagePreview('');setPage(0);setError('');}catch(e){setError(e.message);}}}>读取CSV预览</button></details>
    </>}
    {step===2&&<div className="collector-match"><div><h3>3. 关联采集点</h3><p>按站名、装置编号和量测名称匹配唯一的已采集测量点；其他点可通过上一步 CSV 映射或画面编辑器关联。</p></div><button type="button" disabled={locked} onClick={()=>void matchPoints()}>自动关联已采集测量点</button>{matchMessage&&<p role="status">{matchMessage}</p>}{rows.some(r=>Object.keys(r.bindings||{}).length>0)?<details open><summary>查看已关联点位</summary><ul>{rows.flatMap(r=>Object.entries(r.bindings||{}).map(([role,b])=><li key={`${r.key}-${role}`}>{r.code} · {collectorMetrics[role]?.[0]||collectorRoles[role]||role} · {b.pointId} · {b.nodeId}</li>))}</ul></details>:<p className="collector-step-note">尚未关联点位。匹配结果和未匹配项均需人工核对。</p>}</div>}
    {step===3&&<section className="collector-check"><div className="collector-section-heading"><div><h3>4. 预览与检查</h3><p>模板连线并非从图片识别，请对照现场资料核对。</p></div></div><p role={error||saveError||generated.error?'alert':'status'}>{error||saveError||generated.error||(pack&&budget?`${rows.length}台设备 · ${pack.scenes.length}张画面 · 当前图总览${budget.overview}/256点 · 单设备详情最多${budget.detail}/32点 · 合并去重最多${budget.combined}/288点 · ${pack.issues.length}项发布前待处理`:'画面尚不可预览。')}</p>{pack?.issues.length>0&&<details><summary>查看必需配置缺项</summary><ul>{pack.issues.slice(0,100).map((issue,i)=><li key={i}>{issue}</li>)}</ul>{pack.issues.length>100&&<p>仅展示前100项；所有缺项均需在发布前解决。</p>}</details>}<div className="collector-preview">{scene&&<SceneSvg scene={scene} zoom={.35} hideNavigation/>}<nav>{pack?.scenes.map((s,i)=><button key={s.screenId} aria-pressed={page===i} onClick={()=>setPage(i)}>{i+1}</button>)}</nav></div></section>}
    {step!==3&&(error||saveError||generated.error)&&<p role="alert">{error||saveError||generated.error}</p>}
    <footer><span>{step===3?'工程草稿会按站名和编号创建或复用装置，再保存画面。':'确认后继续，随时可以返回修改。'}</span><div className="collector-footer-actions">{step>0&&<button type="button" disabled={locked} onClick={()=>setStep(step-1)}>上一步</button>}{step<3?<button type="button" disabled={locked} onClick={()=>setStep(step+1)}>下一步：{steps[step+1]}</button>:<button type="button" disabled={locked||!pack||!station.trim()} onClick={()=>void savePack()}>保存整套草稿</button>}</div></footer>
  </section></div>;
}
