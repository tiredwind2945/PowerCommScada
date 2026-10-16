import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createScreenClient} from '../../features/screens/client.mjs';
import {createEquipmentClient} from '../../features/equipment/client.mjs';
import {createCadWorkerClient} from '../../features/screens/cad-worker-client.mjs';
import {SceneSvg} from '../../features/screens/SceneSvg.jsx';
import NumericField from '../../features/screens/NumericField.jsx';
import {moveElements,validateScene} from '../../features/screens/model.mjs';
import {semanticEqual} from '../../features/screens/common-selection-value.mjs';
import {fitCadTransform,refitCadScene,cadToScene} from '../../features/screens/cad-background.mjs';
import {fetchEngineeringDrawing,makeCadScene,placeCadEquipment,removeCadEquipment} from './cad-engineering.mjs';
import './cad-engineering.css';

export function CadEngineeringPanel({context,drawings,onSaved,onPendingChange}) {
  const [fileId,setFileId]=useState(drawings[0]?.fileId||''),[scene,setScene]=useState(null),[directory,setDirectory]=useState(null),[points,setPoints]=useState([]);
  const [busy,setBusy]=useState(false),[dirty,setDirty]=useState(false),[blocked,setBlocked]=useState(false),[message,setMessage]=useState(''),[failure,setFailure]=useState(false);
  const [metadata,setMetadata]=useState(null),[layers,setLayers]=useState([]),[bounds,setBounds]=useState(['','','','']),[confirmed,setConfirmed]=useState(false),[units,setUnits]=useState('relative');
  const [stationId,setStation]=useState(''),[areaId,setArea]=useState(''),[name,setName]=useState(''),[deviceId,setDevice]=useState(''),[position,setPosition]=useState({x:120,y:120});
  const [zoom,setZoom]=useState('fit'),[fitZoom,setFitZoom]=useState(.5);const canvas=useRef(null);
  const worker=useRef(null),serial=useRef(0),controller=useRef(null),versions=useRef({screen:'0',revision:'0'}),drag=useRef(null),mounted=useRef(true),callbacks=useRef({context,onSaved,onPendingChange}),busyRef=useRef(false);
  callbacks.current={context,onSaved,onPendingChange};
  const file=drawings.find(f=>f.fileId===fileId),client=useMemo(()=>createScreenClient(context),[context.projectId,context.revisionId,context.csrfToken]);
  useEffect(()=>{callbacks.current.onPendingChange?.(busy||dirty||blocked);},[busy,dirty,blocked]);
  useEffect(()=>()=>{mounted.current=false;++serial.current;controller.current?.abort();worker.current?.close();callbacks.current.onPendingChange?.(false);},[]);
  useEffect(()=>{if(!scene||!canvas.current)return;const update=()=>setFitZoom(Math.max(.1,Math.min(1,(canvas.current.clientWidth-4)/scene.width)));const observer=new ResizeObserver(update);observer.observe(canvas.current);update();return()=>observer.disconnect();},[!!scene,scene?.width]);
  function error(error){if(!mounted.current)return;setFailure(true);setMessage(error.message||'CAD 操作未完成。');if(error.status===401)callbacks.current.context.onSessionExpired?.();}
  function begin(){busyRef.current=true;setBusy(true);setFailure(false);}
  function finish(){if(mounted.current){busyRef.current=false;setBusy(false);}}
  async function load(){
    if(!file||busyRef.current)return;
    begin();const token=++serial.current;controller.current?.abort();worker.current?.close();const abort=new AbortController();controller.current=abort;
    setScene(null);setMetadata(null);setDirty(false);setBlocked(false);setMessage('正在读取工程原图和设备目录…');
    try{
      const [original,list,devices]=await Promise.all([fetchEngineeringDrawing({...context,file,signal:abort.signal}),client.list(false,abort.signal),createEquipmentClient(context).draft(abort.signal)]);
      if(list.revisionRowVersion!==devices.revisionRowVersion)throw Error('工程读取期间发生变化，请重新读取。');
      const summary=list.screens.find(s=>s.cadSourceFileId===file.fileId),stored=summary?await client.get(summary.screenId,false,abort.signal):null;
      if(stored&&stored.revisionRowVersion!==list.revisionRowVersion)throw Error('画面读取期间发生变化，请重新读取。');
      const all=[];let cursor='';do{const page=await client.points({afterPointId:cursor,signal:abort.signal});if(page.revisionRowVersion!==list.revisionRowVersion)throw Error('点位读取期间发生变化，请重新读取。');all.push(...page.points);cursor=page.nextAfterPointId||'';if(all.length>2000)throw Error('CAD 定位点目录超过本轮 2000 点预算。');}while(cursor);
      const reader=createCadWorkerClient();worker.current=reader;const info=await reader.load(original);
      if(!mounted.current||token!==serial.current)return;
      setMetadata(info);setDirectory(devices.directory);setPoints(all);setScene(stored?.scene||null);
      versions.current={screen:stored?.rowVersion||'0',revision:list.revisionRowVersion};
      const cad=stored?.scene.cadBackground;
      setLayers(cad?cad.plan.layers.map(l=>l.name).filter(n=>info.layers.some(l=>l.name===n)):info.layers.map(l=>l.name));
      setBounds(cad?.plan.bounds.map(String)||['','','','']);setUnits(cad?.plan.units||info.units);setConfirmed(false);setStation(cad?.stationId||devices.directory.stations[0]?.stationId||'');setArea(cad?.areaId||'');setName(stored?.scene.name||file.name.replace(/\.(dxf|dwg)$/i,''));setDevice('');
      setMessage(cad?(cad.sourceSha256===file.sha256?'已读取保存的底图和设备位置。':'原图已更新；当前仍显示旧底图。请预览转换结果后保存更新。'):'请选择图层和范围，确认单位、比例与原点后生成底图。');
    }catch(e){if(token===serial.current)error(e);}finally{if(token===serial.current)finish();}
  }
  useEffect(()=>{void load();},[fileId,context.projectId,context.revisionId]);
  function change(next){const errors=validateScene(next);if(errors.length)throw Error(errors[0]);setScene(next);setDirty(true);setFailure(false);setMessage('修改尚未保存，发布前请保存底图与定位。');}
  async function convert(){
    if(busyRef.current||!worker.current||!confirmed)return;
    begin();try{
      const options={layers};if(bounds.some(v=>v!=='')){if(bounds.some(v=>v===''))throw Error('裁剪范围需要完整填写四个坐标。');options.bounds=bounds.map(Number);}
      const plan=await worker.current.parse(options);if(metadata.units==='relative')plan.units=units;
      const next=makeCadScene({projectId:context.projectId,file,plan,stationId,areaId,name,existing:scene,unitsConfirmed:confirmed});change(next);
      setMessage('底图已转换，请核对预览并定位设备；保存后进入工程草稿。');
    }catch(e){error(e);}finally{finish();}
  }
  async function save(){
    if(!scene||!dirty||busyRef.current||blocked)return;begin();const candidate=structuredClone(scene),expected={...versions.current};
    try{
      let saved;
      try{saved=await client.save(candidate,expected.screen,expected.revision);}
      catch(e){if(![0,502,503,504].includes(e.status))throw e;
        try{const found=await client.get(candidate.screenId,false);if(found.rowVersion!==(BigInt(expected.screen)+1n).toString()||!semanticEqual(found.scene,candidate))throw Error('画面保存结果仍待核验。');saved=found;}
        catch{setBlocked(true);throw Error('保存结果待核验；请重新读取同一画面，不要重复保存。');}}
      if(!mounted.current)return;
      versions.current={screen:saved.rowVersion,revision:saved.revisionRowVersion};setScene(saved.scene);setDirty(false);setMessage('底图与设备位置已保存到工程草稿，发布后在运行页显示。');
      await callbacks.current.onSaved?.(saved);
    }catch(e){if(e.status===409)setBlocked(true);error(e);}finally{finish();}
  }
  const locked=busy||blocked||context.locked;
  const devices=directory?.equipment.filter(d=>d.stationId===stationId&&(!areaId||d.areaId===areaId))||[];
  const located=new Set(scene?.elements.filter(e=>e.equipmentId).map(e=>e.equipmentId)||[]),device=directory?.equipment.find(d=>d.equipmentId===deviceId);
  function place(id,p){if(locked||!scene)return;try{const selected=directory.equipment.find(d=>d.equipmentId===id);if(!selected)throw Error('请从当前工程设备目录选择设备。');setDevice(id);
    const existing=scene.elements.find(e=>e.equipmentId===id);change(existing?moveElements(scene,scene.elements.filter(e=>e.equipmentId===id).map(e=>e.id),p.x-existing.x,p.y-existing.y,false):placeCadEquipment(scene,selected,points,p));setPosition(p);
  }catch(e){error(e);}}
  function svgPoint(event){const svg=event.currentTarget.tagName.toLowerCase()==='svg'?event.currentTarget:event.currentTarget.querySelector('svg');const matrix=svg?.getScreenCTM();if(!matrix)throw Error('画布尚未就绪。');const p=svg.createSVGPoint();p.x=event.clientX;p.y=event.clientY;const q=p.matrixTransform(matrix.inverse());return {x:Math.max(0,Math.min(scene.width-40,q.x)),y:Math.max(0,Math.min(scene.height-40,q.y))};}
  function pointer(event,element){if(locked||!element.equipmentId)return;event.preventDefault();event.stopPropagation();setDevice(element.equipmentId);const anchor=scene.elements.find(e=>e.equipmentId===element.equipmentId);setPosition({x:anchor.x,y:anchor.y});if(event.type!=='pointerdown')return;const svg=event.currentTarget.ownerSVGElement;const p=svg.createSVGPoint();p.x=event.clientX;p.y=event.clientY;const q=p.matrixTransform(svg.getScreenCTM().inverse());drag.current={start:q,scene,id:element.equipmentId};svg.setPointerCapture(event.pointerId);}
  function dragMove(event){if(!drag.current||locked)return;try{const p=svgPoint(event),d=drag.current,next=moveElements(d.scene,d.scene.elements.filter(e=>e.equipmentId===d.id).map(e=>e.id),p.x-d.start.x,p.y-d.start.y,false);change(next);const anchor=next.elements.find(e=>e.equipmentId===d.id);setPosition({x:Math.round(anchor.x*10)/10,y:Math.round(anchor.y*10)/10});}catch(e){drag.current=null;error(e);}}
  const outside=scene?.cadBackground&&[scene.cadBackground.plan.bounds.slice(0,2),scene.cadBackground.plan.bounds.slice(2)].map(p=>cadToScene(p,scene.cadBackground.transform)).some(p=>p.x<0||p.x>scene.width||p.y<0||p.y>scene.height);
  return <section className="cad-engineering" aria-label="CAD 底图与设备定位">
    <div className="ps-preview-bar"><h2>CAD 底图与设备定位</h2><div><button type="button" disabled={busy||context.locked} onClick={()=>void load()}>{dirty&&!blocked?'放弃未保存修改并重新读取':'重新读取并核对'}</button><button type="button" className="ps-primary" disabled={locked||!dirty||!scene} onClick={()=>void save()}>保存底图与定位</button></div></div>
    <p className={failure?'ps-message ps-error':'ps-message'} role={failure?'alert':'status'}>{message}</p>
    <div className="ps-grid"><label>工程 CAD 原图<select value={fileId} disabled={busy||dirty||blocked} onChange={e=>setFileId(e.target.value)}>{drawings.map(f=><option key={f.fileId} value={f.fileId}>{f.name}</option>)}</select></label><label>画面名称<input value={name} maxLength={128} disabled={locked} onChange={e=>{setName(e.target.value);if(scene)change({...scene,name:e.target.value});}}/></label></div>
    {metadata&&<details className="cad-source-options" open={!scene||undefined}><summary>图层、裁剪范围与底图坐标</summary><fieldset disabled={locked}>
      <div className="ps-grid"><label>站点<select value={stationId} onChange={e=>{setStation(e.target.value);setArea('');setConfirmed(false);}}>{directory?.stations.map(s=><option key={s.stationId} value={s.stationId}>{s.name}</option>)}</select></label><label>区域 / 楼层<select value={areaId} onChange={e=>{setArea(e.target.value);setConfirmed(false);}}><option value="">整个站点 / 暂不限定楼层</option>{directory?.areas.filter(a=>a.stationId===stationId).map(a=><option key={a.areaId} value={a.areaId}>{a.name}</option>)}</select></label>
      <label>底图坐标单位<select value={units} disabled={metadata.units!=='relative'} onChange={e=>{setUnits(e.target.value);setConfirmed(false);}}><option value="relative">相对单位</option><option value="m">米</option><option value="mm">毫米</option></select></label></div>
      <p>已声明单位的 CAD 会换算为米，裁剪坐标使用底图坐标单位；未声明单位时请明确选择，或保留相对单位。</p>
      <div className="cad-layer-list">{metadata.layers.map(l=><label key={l.name}><input type="checkbox" checked={layers.includes(l.name)} onChange={e=>{setLayers(e.target.checked?[...layers,l.name]:layers.filter(n=>n!==l.name));setConfirmed(false);}}/>{l.name}（{l.count}）</label>)}</div>
      <div className="ps-grid">{['最小 X','最小 Y','最大 X','最大 Y'].map((label,n)=><label key={label}>{label}<input type="number" value={bounds[n]} placeholder="不裁剪" onChange={e=>{setBounds(bounds.map((v,i)=>i===n?e.target.value:v));setConfirmed(false);}}/></label>)}</div>
      <label className="cad-confirm"><input type="checkbox" checked={confirmed} onChange={e=>setConfirmed(e.target.checked)}/>已核对图层、范围和长度单位；转换采用二维平面坐标，不推断建筑高度。</label>
      <button type="button" disabled={!confirmed||!layers.length} onClick={()=>void convert()}>{scene?'预览原图更新（保留现有位置）':'转换并预览底图'}</button>
      {scene&&<><div className="ps-grid">{['scale','offsetX','offsetY'].map((key,n)=><label key={key}>{['显示比例','画布原点 X','画布原点 Y'][n]}<NumericField disabled={locked} resetKey={`${scene.screenId}:${key}`} value={scene.cadBackground.transform[key]} min={key==='scale'?Number.MIN_VALUE:-1e15} max={key==='scale'?1e12:1e15} onCommit={value=>change({...scene,cadBackground:{...scene.cadBackground,transform:{...scene.cadBackground.transform,[key]:value}}})}/></label>)}</div><button type="button" onClick={()=>{try{change(refitCadScene(scene,fitCadTransform(scene.cadBackground.plan.bounds,scene.width,scene.height)));}catch(e){error(e);}}}>重新适配画布并保持设备 CAD 坐标</button><p>平移或修改比例只调整底图；重新适配会同步映射图元位置。更新原图默认保持原比例、原点、设备身份和绑定。</p></>}
    </fieldset></details>}
    {scene&&<><div className="ps-toolbar"><label>底图缩放<select value={zoom} onChange={e=>setZoom(e.target.value)}><option value="fit">适应画布</option>{[.5,.75,1,1.5].map(n=><option key={n} value={String(n)}>{n*100}%</option>)}</select></label></div><div className="cad-workbench"><aside aria-label="待定位设备"><h3>设备目录</h3><p>当前画面已定位 {located.size} 台。选择设备后点击底图，或拖到对应位置。</p>{devices.map(d=><button key={d.equipmentId} type="button" draggable={!locked} disabled={locked} aria-pressed={deviceId===d.equipmentId} onClick={()=>{setDevice(d.equipmentId);const e=scene.elements.find(e=>e.equipmentId===d.equipmentId);if(e)setPosition({x:e.x,y:e.y});}} onDragStart={e=>{setDevice(d.equipmentId);e.dataTransfer.setData('application/x-powercomm-equipment',d.equipmentId);}}>{d.name}<small>{located.has(d.equipmentId)?'已定位':'待定位'} · {d.pointBindings.length} 个绑定点</small></button>)}{!devices.length&&<p>此站点 / 区域尚无设备。</p>}</aside>
      <div className="cad-canvas" ref={canvas} onDragOver={e=>e.preventDefault()} onDrop={e=>{e.preventDefault();place(e.dataTransfer.getData('application/x-powercomm-equipment'),svgPoint(e));}} onPointerMove={dragMove} onPointerUp={()=>{drag.current=null;}} onPointerCancel={()=>{drag.current=null;}}>
        <SceneSvg scene={scene} zoom={zoom==='fit'?fitZoom:Number(zoom)} selection={scene.elements.filter(e=>e.equipmentId===deviceId).map(e=>e.id)} onElementPointer={pointer} onCanvasPointer={e=>{if(deviceId&&!located.has(deviceId))place(deviceId,svgPoint(e));}}/>
      </div></div>
      {outside&&<p role="alert">更新后的部分底图超出当前画布，可重新适配画布，或收窄图层 / 裁剪范围。</p>}
      <div className="ps-grid"><label>定位 X<input type="number" min="0" max="10000" value={position.x} disabled={locked} onChange={e=>setPosition({...position,x:Number(e.target.value)})}/></label><label>定位 Y<input type="number" min="0" max="10000" value={position.y} disabled={locked} onChange={e=>setPosition({...position,y:Number(e.target.value)})}/></label><button type="button" disabled={locked||!device} onClick={()=>place(deviceId,position)}>定位 / 移动所选设备</button><button type="button" disabled={locked||!located.has(deviceId)} onClick={()=>{change(removeCadEquipment(scene,deviceId));}}>移除所选设备图元</button></div>
      <p>移动、移除图元只修改当前画面位置。设备目录、逻辑点身份及已发布配置保持各自版本。</p>
      {!!scene.cadBackground.plan.warnings.length&&<details><summary>CAD 转换提示（{scene.cadBackground.plan.warnings.length}）</summary>{scene.cadBackground.plan.warnings.map((w,n)=><p key={n}>{w}</p>)}</details>}
    </>}
  </section>;
}
