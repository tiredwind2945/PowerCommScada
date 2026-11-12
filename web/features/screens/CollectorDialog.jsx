import React,{useEffect,useMemo,useRef,useState} from 'react';
import {generateCollectorPack,parseCollectorCsv,collectorCsvHeader,collectorMetrics,collectorRoles} from './collector-generator.mjs';
import {findTransformerSymbols,collectorRowsFromSymbols} from './collector-image.mjs';
import {matchCollectorMeasurements} from './collector-match.mjs';
import {collectorSlots,collectorSlotIncomplete} from './collector-binding.mjs';
import {CollectorBindings} from './CollectorBindings.jsx';
import {createEquipmentClient} from '../equipment/client.mjs';
import {newStableId} from '../equipment/model.mjs';
import {persistPendingEquipmentOperation,clearPendingEquipmentOperation,readPendingEquipmentOperation} from '../equipment/pending.mjs';
import {planCollectorEquipment} from './collector-equipment.mjs';
import {SceneSvg} from './SceneSvg.jsx';
import {collectorElements,elementReferences} from './collector.mjs';
import {ArrowLeft,ArrowRight,FileArrowUp,ImageSquare,WarningCircle} from '@phosphor-icons/react';
import './collector.css';
export function CollectorDialog({projectId,revisionId,revisionVersion,csrfToken,actorUserId,screenClient,busy,pending,equipmentPending,saveError='',onReconcile,onReconcileEquipment,onEquipmentPending,onEquipmentSaved,onPreflight,onSave,onClose,embedded=false}){
  const [station,setStation]=useState(''),[prefix,setPrefix]=useState(`collector-${crypto.randomUUID().slice(0,8)}`),[rows,setRows]=useState(()=>[{key:'device-1',code:'设备1',line:'线路1',branchBox:'',equipmentId:'',variant:'single',bindings:{},notApplicable:[]}]),[source,setSource]=useState('configured'),[error,setError]=useState(''),[page,setPage]=useState(0),[csv,setCsv]=useState(collectorCsvHeader+'\n');
  const [imagePreview,setImagePreview]=useState(''),[imageMessage,setImageMessage]=useState(''),[imageBusy,setImageBusy]=useState(false),[imageName,setImageName]=useState('');
  const [matchBusy,setMatchBusy]=useState(false),[matchMessage,setMatchMessage]=useState('');
  const [pickerBusy,setPickerBusy]=useState(false);
  const [pickerOpen,setPickerOpen]=useState(false);
  const [step,setStep]=useState(0);
  const [selectedDevice,setSelectedDevice]=useState('');
  const [pointNames,setPointNames]=useState({});
  const [reviewAttempted,setReviewAttempted]=useState(false);
  const stationInput=useRef(null),reviewInputs=useRef(new Map());
  const equipmentContext=useMemo(()=>({projectId,revisionId,csrfToken,actorUserId}),[projectId,revisionId,csrfToken,actorUserId]);
  const equipmentClient=useMemo(()=>createEquipmentClient(equipmentContext),[equipmentContext]);
  const matchAbort=useRef(null);
  const autoBindings=useRef(new Set());
  const suppressedBindings=useRef(new Set());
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
  const hasManualBindings=row=>Object.keys(row?.bindings||{}).some(role=>!autoBindings.current.has(JSON.stringify([row.key,role])));
  const edit=(index,key,value)=>{if(key==='variant'&&value==='single'&&['lv2','out2'].some(role=>rows[index]?.bindings?.[role])){setError('请先在“关联采集点”中解除第二支路的关联，再切换为单支路。');return;}setError('');setRows(previous=>previous.map((r,i)=>i===index?{...withoutAutoBindings(r),...(key==='code'?{equipmentId:'',codeNeedsConfirmation:false}:{}),[key]:value}:r));setMatchMessage(key==='code'&&hasManualBindings(rows[index])?'编号已修改，请核对保留的手动关联。':'');};
  function updateBinding(key,role,action,binding,pointName){
    const pair=JSON.stringify([key,role]);autoBindings.current.delete(pair);
    if(action==='bind')suppressedBindings.current.delete(pair);else suppressedBindings.current.add(pair);
    if(action==='bind'&&pointName)setPointNames(previous=>({...previous,[binding.pointId]:pointName}));
    setRows(previous=>previous.map(row=>{if(row.key!==key)return row;const bindings={...row.bindings},notApplicable=(row.notApplicable||[]).filter(item=>item!==role);if(action==='bind')bindings[role]=binding;else if(action==='clear'||action==='notApplicable')delete bindings[role];if(action==='notApplicable')notApplicable.push(role);return {...row,bindings,notApplicable};}));
    setMatchMessage('');
  }
  async function readImage(file){
    const serial=++imageRequest.current;setImageMessage('');setImagePreview('');setImageName('');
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
        setImagePreview(canvas.toDataURL('image/png'));setImageName(file.name);
        if(symbols.length>32)setImageMessage(`识别到 ${symbols.length} 个疑似符号，超过单次 32 台上限；请裁剪图片后重新导入。原设备清单未改变。`);
        else if(symbols.length){autoBindings.current.clear();suppressedBindings.current.clear();setSelectedDevice('');setRows(collectorRowsFromSymbols(symbols));setPage(0);setSource('configured');setError('');setMatchMessage('');setImageMessage(`识别到 ${symbols.length} 个疑似变压器符号，请对照原图核对装置和线路。编号为自动生成，可修改。`);}
        else setImageMessage('没有识别到变压器符号；当前设备清单未改变。可以更换清晰图片或手动调整数量。');
      }finally{bitmap.close();}
    }catch(reason){if(serial===imageRequest.current)setImageMessage(reason.message||'图片无法读取，请更换图片。');}
    finally{if(serial===imageRequest.current)setImageBusy(false);}
  }
  function resizeRows(value){
    const count=Number(value);if(!Number.isInteger(count)||count<1||count>32)return;
    setRows(previous=>{const next=previous.slice(0,count),used=new Set(next.map(row=>row.code.trim().normalize('NFC').toLowerCase()));let number=1;
      while(next.length<count){while(used.has(`设备${number}`.toLowerCase()))number++;const code=`设备${number++}`;used.add(code.toLowerCase());next.push({key:`image-device-${crypto.randomUUID()}`,code,line:'线路1',branchBox:'',equipmentId:'',variant:'single',bindings:{},notApplicable:[]});}return next;});setPage(0);
  }
  async function readMatches(inputRows,signal){
      const definitions=new Map(),authorized=new Map(),codes=[...new Set(inputRows.filter(row=>!row.codeNeedsConfirmation).map(row=>row.code.trim()).filter(Boolean))];
      for(const code of codes){
        let after='',pages=0;
        do{const result=await screenClient.points({search:code,afterPointId:after,signal});
          if(result.revisionRowVersion!==revisionVersion)throw new Error('工程草稿已变化，请重新读取后匹配。');
          for(const point of result.points){definitions.set(point.pointId,{id:point.pointId,name:point.name,type:point.type,unit:point.unit});authorized.set(point.pointId,point);}
          after=result.nextAfterPointId||'';if(++pages>=5&&after)throw new Error(`“${code}”的授权点位过多，请细化设备编号后重试。`);
        }while(after);
      }
      return {...matchCollectorMeasurements(station,inputRows,[...definitions.values()],[...authorized.values()],suppressedBindings.current),names:Object.fromEntries([...definitions.values()].map(point=>[point.id,point.name]))};
  }
  async function matchPoints(){
    if(!station.trim()||!revisionVersion||!revisionId||!screenClient){setMatchMessage('请先填写站名并读取当前工程草稿。');return;}
    if(rows.length>32){setMatchMessage('请按不超过 32 台分批匹配。');return;}
    const controller=new AbortController();matchAbort.current=controller;setMatchBusy(true);setMatchMessage('正在读取当前工程的授权点位…');
    try{
      const result=await readMatches(rows,controller.signal);
      for(const pair of result.added)autoBindings.current.add(JSON.stringify(pair));
      setPointNames(previous=>({...previous,...result.names}));
      setRows(result.rows);setMatchMessage(`自动关联 ${result.matched} 个测量点。未关联可能是名称、单位、授权范围或来源不匹配；开关状态需手动选择。`);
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
      const plan=planCollectorEquipment(current.directory,station,rows);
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
  const locked=busy||matchBusy||imageBusy||pickerBusy||!!pending||!!equipmentPending;
  const steps=['导入图片','核对装置','关联采集点','预览与检查'];
  const bindingCount=rows.reduce((count,row)=>count+Object.keys(row.bindings||{}).length,0);
  const pendingDevices=rows.map(row=>({row,missing:collectorSlots(row).filter(slot=>collectorSlotIncomplete(row,slot.role))})).filter(item=>item.missing.length);
  const pendingSlots=pendingDevices.reduce((count,item)=>count+item.missing.length,0);
  const missingStation=!station.trim();
  const missingCode=rows.findIndex(row=>!row.code?.trim()||row.codeNeedsConfirmation);
  const missingLine=rows.findIndex(row=>!row.line?.trim());
  const reviewMessage=missingStation?'请填写站名。':missingCode>=0?`请填写第 ${missingCode+1} 台装置的编号。`:missingLine>=0?`请填写第 ${missingLine+1} 台装置所属线路。`:'';
  function goToStep(next){
    if(next>=2&&reviewMessage){
      setReviewAttempted(true);setStep(1);
      requestAnimationFrame(()=>{if(missingStation)stationInput.current?.focus();else reviewInputs.current.get(`${missingCode>=0?missingCode:missingLine}:${missingCode>=0?'code':'line'}`)?.focus();});
      return;
    }
    setReviewAttempted(false);setStep(next);
  }
  return <div className={embedded?'collector-inline':'sc-dialog-backdrop'}><section className={`collector-dialog${pickerOpen?' collector-dialog--picking':''}`} role={embedded?'region':'dialog'} aria-modal={embedded?undefined:'true'} aria-label="从图片生成接线图"><header><div><h2>从图片生成接线图</h2><p>导入参考图片，核对装置并关联采集点。</p></div><button disabled={locked} onClick={onClose}>{embedded?<><ArrowLeft size={16}/>返回画面编辑</>:'关闭'}</button></header>
    {pending&&<p role="alert">原保存结果待核验。<button disabled={busy} onClick={onReconcile}>核查原保存操作</button></p>}
    {equipmentPending&&<p role="alert">设备保存结果待核验，画面尚未提交。<button disabled={busy||matchBusy} onClick={onReconcileEquipment}>核查原设备操作</button></p>}
    <nav className="collector-steps" aria-label="接线图配置步骤">{steps.map((label,index)=><button type="button" key={label} aria-current={step===index?'step':undefined} disabled={locked} onClick={()=>goToStep(index)}><span>{index+1}</span>{label}</button>)}</nav>
    {step===0&&<>
    <section className="collector-image-import" aria-label="图片识别"><div className="collector-section-heading"><div><h3>导入接线图图片</h3><p>选择现场照片或已有接线图，作为装置核对的参考。</p></div></div>
      <div className="collector-upload-area"><div className="collector-upload-icon"><ImageSquare size={24} aria-hidden="true"/></div><div className="collector-upload-copy"><strong>{imageName||'选择接线图图片'}</strong><span>PNG 或 JPEG，最大 5 MiB · 仅在本地处理</span></div><label className="collector-upload"><FileArrowUp size={16} aria-hidden="true"/>{imageName?'更换图片':'选择图片'}<input aria-label="选择图片" type="file" accept="image/png,image/jpeg" disabled={busy||matchBusy||!!pending||!!equipmentPending||imageBusy} onChange={e=>void readImage(e.target.files?.[0])}/></label></div>
      {imageBusy&&<p role="status" className="collector-feedback">正在本地识别…</p>}{imageMessage&&<p role="status" className="collector-feedback">{imageMessage}</p>}{imagePreview&&<figure className="collector-image-result"><figcaption>识别参考图片 · 红框为疑似装置</figcaption><img src={imagePreview} alt="图片识别结果，红框标记疑似装置"/></figure>}
      <p className="collector-guidance"><WarningCircle size={16} aria-hidden="true"/><span>仅识别双圆、三圆变压器符号，不识别文字、接线关系或点位；请对照原图核对识别结果和模板连线。</span></p></section>
    <p className="collector-step-note">也可以跳过图片，在下一步手动填写装置或导入 CSV 清单。</p></>}
    {step===1&&<>
    <div className="collector-section-heading collector-review-heading"><div><h3>核对装置</h3><p>编号按“设备1、设备2…”自动生成，可根据现场资料修改；图片不识别文字。请核对线路和出线支路。每张图最多 32 台。</p></div></div>
    <fieldset className="collector-station-fields" disabled={busy||imageBusy||!!pending||!!equipmentPending||matchBusy}><label><span>站名 <span aria-hidden="true" className="collector-required">*</span></span><input ref={stationInput} aria-label="站名" value={station} maxLength={96} placeholder="输入站名" aria-required="true" aria-invalid={reviewAttempted&&missingStation||undefined} aria-describedby={reviewAttempted&&missingStation?'collector-station-error':undefined} onChange={e=>{setRows(previous=>previous.map(r=>({...withoutAutoBindings(r),equipmentId:''})));setStation(e.target.value);setMatchMessage(rows.some(hasManualBindings)?'站名已修改，请核对保留的手动关联。':'');}}/>{reviewAttempted&&missingStation&&<small id="collector-station-error" className="collector-field-error">请填写站名</small>}</label><label>装置数量<input type="number" aria-label="装置数量" min="1" max="32" value={rows.length} onChange={e=>resizeRows(e.target.value)}/></label></fieldset>
    <details className="collector-advanced"><summary>画面选项</summary><fieldset disabled={busy||imageBusy||!!pending||!!equipmentPending||matchBusy}><label>新画面前缀<input value={prefix} maxLength={44} onChange={e=>setPrefix(e.target.value)}/></label><label>用途<select value={source} onChange={e=>setSource(e.target.value)}><option value="sample">隔离样板（禁止发布）</option><option value="configured">工程草稿（发布前检查完整性）</option></select></label></fieldset></details>
    <div className="collector-table-title"><strong>装置清单</strong><span>{rows.length} 台</span></div><div className="collector-review-grid">{imagePreview&&<aside className="collector-reference"><strong>参考图片</strong><img src={imagePreview} alt="识别参考图片，红框标记疑似装置"/></aside>}<div className="collector-config-table"><table className={embedded?'collector-device-table':undefined}>{embedded&&<colgroup><col className="collector-col-code"/><col className="collector-col-line"/><col className="collector-col-variant"/><col className="collector-col-action"/></colgroup>}<thead><tr><th scope="col">编号</th><th scope="col">线路</th>{!embedded&&<th scope="col">分支箱</th>}<th scope="col">{embedded?'出线支路':'组件'}</th><th scope="col">操作</th></tr></thead><tbody>{rows.map((r,i)=><tr key={r.key}>{(embedded?['code','line']:['code','line','branchBox']).map(k=><td key={k}><input ref={el=>{const key=`${i}:${k}`;if(el)reviewInputs.current.set(key,el);else reviewInputs.current.delete(key);}} aria-label={`${r.key} ${k}`} aria-required={k!=='branchBox'||undefined} aria-invalid={(k==='code'&&(r.codeNeedsConfirmation||reviewAttempted&&!r.code?.trim())||k==='line'&&reviewAttempted&&!r.line?.trim())||undefined} aria-describedby={k==='code'&&(r.codeNeedsConfirmation||reviewAttempted&&!r.code?.trim())?`collector-code-${r.key}`:k==='line'&&reviewAttempted&&!r.line?.trim()?`collector-line-${r.key}`:undefined} value={r[k]} disabled={busy||matchBusy||imageBusy||!!pending||!!equipmentPending} onChange={e=>edit(i,k,e.target.value)}/>{k==='code'&&(r.codeNeedsConfirmation||reviewAttempted&&!r.code?.trim())&&<small id={`collector-code-${r.key}`} className="collector-code-pending">请填写编号</small>}{k==='line'&&reviewAttempted&&!r.line?.trim()&&<small id={`collector-line-${r.key}`} className="collector-field-error">请填写线路</small>}</td>)}<td><select aria-label={`${r.key} ${embedded?'出线支路':'组件'}`} value={r.variant} disabled={busy||matchBusy||imageBusy||!!pending||!!equipmentPending} onChange={e=>edit(i,'variant',e.target.value)}><option value="dual">双支路</option><option value="single">单支路</option></select></td><td><button type="button" aria-label={`移除${r.code}`} disabled={busy||imageBusy||matchBusy||!!pending||!!equipmentPending||rows.length<=1} onClick={()=>{setRows(previous=>previous.filter((_,index)=>index!==i));setPage(0);setMatchMessage('');}}>移除</button></td></tr>)}</tbody></table></div></div>
    <details><summary>CSV设备清单与点位映射</summary><p>同设备多行分别配置角色：isolator、lv1、lv2、out1、out2、voltage、current、activePower、reactivePower。现场不存在的开关或不显示的测量项填 notApplicable=true；开关状态含义在采集点配置中维护。</p><input type="file" accept=".csv,text/csv" disabled={busy||matchBusy||imageBusy||!!pending||!!equipmentPending} onChange={async e=>{try{const file=e.target.files[0];if(!file)return;if(file.size>1048576)throw new Error('CSV最多1MiB');setCsv(await file.text());}catch(err){setError(err.message);}}}/><textarea aria-label="设备与点位CSV" value={csv} onChange={e=>setCsv(e.target.value)} disabled={busy||matchBusy||imageBusy||!!pending||!!equipmentPending}/><button disabled={busy||matchBusy||imageBusy||!!pending||!!equipmentPending} onClick={()=>{try{const parsed=parseCollectorCsv(csv);autoBindings.current.clear();suppressedBindings.current.clear();setSelectedDevice('');setRows(parsed);setMatchMessage('');setImageMessage('');setImagePreview('');setImageName('');setPage(0);setError('');}catch(e){setError(e.message);}}}>读取CSV预览</button></details>
    </>}
    {step===2&&<div className="collector-match"><div className="collector-section-heading"><div><h3>关联采集点</h3><p>根据现场需要关联点位，也可自动匹配测量点；未关联项可以保留。</p></div><button type="button" disabled={locked} onClick={()=>void matchPoints()}>自动关联已采集测量点</button></div><p className="collector-bind-overview">已关联 {bindingCount} 项 · 未关联 {pendingSlots} 项（可选）</p>{embedded&&<p className="collector-bind-hint">开关状态含义可在“其他工程设置 → 历史采集配置 → 点位状态配置”中统一设置。</p>}{matchMessage&&<p role="status" className="collector-feedback">{matchMessage}</p>}<CollectorBindings rows={rows} selectedKey={selectedDevice} onSelectRow={setSelectedDevice} onUpdate={updateBinding} onBusyChange={setPickerBusy} onPickerChange={setPickerOpen} isAutomatic={(key,role)=>autoBindings.current.has(JSON.stringify([key,role]))} pointNames={pointNames} screenClient={screenClient} revisionVersion={revisionVersion} locked={locked}/></div>}
    {step===3&&<section className="collector-check"><div className="collector-section-heading"><div><h3>预览与检查</h3><p>模板连线并非从图片识别，请对照现场资料核对。</p></div></div><p className="collector-check-status" role={error||saveError||generated.error?'alert':'status'}>{error||saveError||generated.error||(pack&&budget?`${rows.length} 台装置 · ${pack.scenes.length} 张画面 · ${pendingSlots} 项未关联（可选）`:'画面尚不可预览。')}</p>{source==='configured'&&<p className="collector-step-note">保存时将创建或复用站点与装置；未关联的开关显示未知，测量值显示为 —。已关联的开关需在点位状态配置中明确分合含义。</p>}{pendingDevices.length>0&&<details open><summary>含未关联项的装置（{pendingDevices.length}）</summary><div className="collector-pending-devices">{pendingDevices.map(({row,missing})=><div key={row.key}><span><strong>{row.code}</strong> · {row.line} · 未关联 {missing.length} 项（可选）</span><button type="button" disabled={locked} onClick={()=>{setSelectedDevice(row.key);goToStep(2);}}>查看关联</button></div>)}</div></details>}{source==='sample'&&<p className="collector-save-hint">隔离样板不能发布为现场画面。</p>}<div className="collector-preview"><div className="collector-preview-heading"><strong>画面预览</strong><span>草稿预览，不代表现场运行状态</span></div>{scene&&<SceneSvg scene={scene} zoom={.35} hideNavigation/>}<nav aria-label="预览画面">{pack?.scenes.map((s,i)=><button key={s.screenId} aria-label={`预览第 ${i+1} 张画面`} aria-pressed={page===i} onClick={()=>setPage(i)}>{i+1}</button>)}</nav></div></section>}
    {step!==3&&(error||saveError||generated.error)&&<p role="alert">{error||saveError||generated.error}</p>}
    {step===1&&reviewAttempted&&reviewMessage&&<p className="collector-review-error" role="alert">{reviewMessage}</p>}
    <footer><span>{step===3?'保存后仍需检查并发布工程，运行画面才会更新。':'可返回上一步修改，当前内容尚未保存。'}</span><div className="collector-footer-actions">{step>0&&<button type="button" disabled={locked} onClick={()=>goToStep(step-1)}><ArrowLeft size={15} aria-hidden="true"/>上一步</button>}{step<3?<button type="button" disabled={locked} onClick={()=>goToStep(step+1)}>下一步：{steps[step+1]}<ArrowRight size={15} aria-hidden="true"/></button>:<button type="button" disabled={locked||!pack||!station.trim()} onClick={()=>void savePack()}>保存整套草稿</button>}</div></footer>
  </section></div>;
}
