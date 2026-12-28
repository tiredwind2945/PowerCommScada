import React,{useEffect,useMemo,useRef,useState} from 'react';
import {Check,Crosshair,Cube,Plus,Trash,UploadSimple} from '@phosphor-icons/react';
import {Dialog} from '../../../shared/ui/engineering-ui.jsx';
import {Tooltip} from '../../../shared/ui/Tooltip.jsx';
import {randomUuid} from '../../../shared/crypto/browser-crypto.mjs';
import {importSite,readSite,saveSite,siteBytes,siteCoordinates,siteError,siteSize} from './site-model.mjs';
import {SiteCanvas} from './SiteCanvas.jsx';
import './site-editor.css';

const fields=[
  ['east','东坐标 (m)'],['north','北坐标 (m)'],['height','高程 (m)'],
  ['distance','水平距离 (m)'],['bearing','方位角 (°)']
];
const references=[['origin','原点'],['axis','方向点']];
const position=point=>point?.map(n=>n.toFixed(3)).join('，')||'未选取';
const deviceKey=id=>'equipment:'+id;
const sizeText=n=>n<1024*1024?Math.ceil(n/1024)+' KiB':(n/1024/1024).toFixed(1)+' MiB';
const resource=({sha256,bytes,file})=>({sha256,bytes,file});

export function SiteModelDialog({context,directory,revisionRowVersion,editable,initialDevice,onClose,onPendingChange,onSaved}){
  const {projectId,revisionId,readOnly}=context;
  const [stationId,setStation]=useState(initialDevice?.stationId||directory.stations[0].stationId);
  const [page,setPage]=useState(null),[model,setModel]=useState(null);
  const [busy,setBusy]=useState('正在读取现场模型…'),[blocked,setBlocked]=useState(false);
  const [error,setError]=useState(''),[confirm,setConfirm]=useState(null),[picking,setPicking]=useState('');
  const [selected,setSelected]=useState(''),[equipmentId,setEquipment]=useState(''),[query,setQuery]=useState('');
  const [probe,setProbe]=useState(null);
  const [zoneId,setZoneId]=useState(''),[far,setFar]=useState(false);
  const [preview,setPreview]=useState(null),[reload,setReload]=useState(0),[progress,setProgress]=useState(null);
  const fileInput=useRef(null),fileTarget=useRef('detail'),request=useRef(null),pending=useRef(onPendingChange);
  pending.current=onPendingChange;
  const dirty=!!page&&model!==page.model;
  const stale=page&&page.revisionRowVersion!==revisionRowVersion;
  const locked=!editable||readOnly||!page||!!busy||blocked||stale;
  const devices=useMemo(()=>directory.equipment.filter(device=>device.stationId===stationId),[directory,stationId]);
  const names=useMemo(()=>new Map(devices.map(device=>[device.equipmentId,device.name])),[devices]);
  const anchors=useMemo(()=>new Map(model?.anchors.map(anchor=>[anchor.equipmentId,anchor.point])),[model?.anchors]);
  const calibration=model?.calibration;
  const zones=model?.zones||[];
  const scene=zoneId?zones.find(zone=>zone.id===zoneId):model;
  const asset=far?scene?.far:scene;
  const assetKey=asset&&JSON.stringify([projectId,revisionId,stationId,page.setupRowVersion,asset.sha256,asset.bytes]);
  const activePreview=assetKey&&preview?.key===assetKey?preview:null;
  const bytes=activePreview?.bytes;
  const preciseLocked=locked||far||!bytes;
  const markers=useMemo(()=>!model?[]:[
    ...references.filter(([key])=>calibration[key]).map(([key,label])=>({id:key,label,point:calibration[key],tone:'reference'})),
    ...model.anchors.filter(a=>names.has(a.equipmentId)).map(a=>({id:deviceKey(a.equipmentId),label:names.get(a.equipmentId),point:a.point,tone:'normal'}))
  ],[model,names]);
  const validNumbers=calibration&&fields.every(([key])=>Number.isFinite(calibration[key]));
  const issue=useMemo(()=>{
    if(!model)return '';
    if([model,...zones].some(item=>!item.name.trim()))return '请填写主模型和分区名称。';
    if(!calibration.origin||!calibration.axis)return '请在模型上选取原点和方向点。';
    if(!validNumbers)return '请填写完整的标定参数。';
    if(model.anchors.some(anchor=>!names.has(anchor.equipmentId)))return '有设备已移出本站，请先解除对应锚点。';
    return siteError(model);
  },[model,names]);
  const marker=markers.find(marker=>marker.id===selected);
  const point=marker?.point||(!selected&&probe);
  const coordinates=point&&!issue?siteCoordinates(calibration,point):null;
  const saveDisabled=locked||!dirty||!!issue||!!picking||!!model&&!activePreview;

  useEffect(()=>{
    pending.current(true);
    return ()=>pending.current(false);
  },[]);
  useEffect(()=>{
    if(!dirty)return;
    const warn=event=>{event.preventDefault();event.returnValue='';};
    window.addEventListener('beforeunload',warn);
    return ()=>window.removeEventListener('beforeunload',warn);
  },[dirty]);
  function fail(reason){
    setPicking('');
    const denied=reason.status===401||reason.status===403;
    if(denied){setModel(null);setPage(null);setConfirm(null);}
    if(denied||reason.status===409||reason.unknown)setBlocked(true);
    setError(reason.unknown?'保存结果未知，请关闭后重新打开现场模型，核对草稿。':
      reason.status===409?'工程版本已变化，请关闭并刷新配置后重新核对。':reason.message||'现场模型读取失败。');
    if(reason.status===401)context.onSessionExpired?.();
  }
  useEffect(()=>{
    const controller=new AbortController(),{signal}=controller;
    request.current=controller;
    setPage(null);setModel(null);setBusy('正在读取现场模型目录…');setError('');setBlocked(false);
    setZoneId('');setFar(false);setProgress(null);
    setPicking('');setQuery('');setSelected('');setProbe(null);
    const device=devices.find(d=>d.equipmentId===initialDevice?.equipmentId)||devices[0];
    setEquipment(device?.equipmentId||'');
    void readSite({projectId,revisionId,stationId,published:!!readOnly,signal}).then(result=>{
      if(signal.aborted)return;
      if(result.revisionId!==revisionId||result.model&&result.model.stationId!==stationId)
        throw Object.assign(Error('现场模型范围或版本已变化。'),{status:409});
      setPage(result);setModel(result.model);
      if(device)setSelected(deviceKey(device.equipmentId));
    }).catch(reason=>{if(!signal.aborted)fail(reason);}).finally(()=>{if(!signal.aborted)setBusy('');});
    return ()=>controller.abort();
  },[projectId,revisionId,stationId,readOnly]);

  // Keep only the displayed level in memory. Editing names, survey fields or
  // anchors never re-fetches a resource with the same version and digest.
  useEffect(()=>{
    setPreview(null);
    if(!assetKey)return;
    const controller=new AbortController(),{signal}=controller;
    void siteBytes(asset,{signal}).then(buffer=>{
      if(!signal.aborted)setPreview({key:assetKey,bytes:buffer});
    }).catch(reason=>{
      if(signal.aborted)return;
      if([401,403,409].includes(reason.status)){fail(reason);return;}
      setPreview({key:assetKey,error:reason.message||'模型文件读取失败，请重新加载。'});
    });
    return ()=>controller.abort();
  },[assetKey,reload]);

  function change(next){
    if(locked)return;
    setModel(next);setPicking('');setError('');setProbe(null);
  }
  function showScene(id,distant=false){
    setZoneId(id);setFar(distant);setPicking('');setProbe(null);
  }
  function withScene(next){
    return zoneId?{...model,zones:zones.map(zone=>zone.id===zoneId?next:zone)}:next;
  }
  function removeScene(){
    if(!zoneId){
      setConfirm({title:'移除现场模型？',text:'保存后将移除主模型、全部分区、标定和设备锚点。',label:'确认移除',
        action:()=>{change(null);showScene('');}});
      return;
    }
    setConfirm({title:'移除分区？',text:'将移除“'+scene.name+'”的精细和远景模型。保留整站标定和设备锚点。',label:'确认移除',
      action:()=>{change({...model,zones:zones.filter(zone=>zone.id!==zoneId)});showScene('');}});
  }
  function removeFar(){
    setConfirm({title:'移除远景模型？',text:'此场景将始终使用精细模型。',label:'确认移除',
      action:()=>{const next={...scene};delete next.far;change(withScene(next));showScene(zoneId);}});
  }
  function discardThen(action){
    if(!dirty){action();return;}
    setConfirm({title:'放弃现场模型修改？',text:'本次未保存的模型、标定和设备锚点修改将丢失。',label:'放弃修改',action});
  }
  function openFile(target){
    fileTarget.current=target;fileInput.current.click();
  }
  async function chooseFile(file,target){
    if(!file||locked)return;
    const {signal}=request.current;
    setBusy('正在检查 GLB 文件…');setPicking('');setError('');
    try{
      const imported=await importSite(file,stationId,{signal});
      if(signal.aborted)return;
      let next,id=zoneId,warning='';
      if(target==='zone'){
        if(zones.length>=12)throw Error('每站最多 12 个分区，请先移除不再使用的分区。');
        id='zone-'+randomUuid();
        next={...model,zones:[...zones,{id,name:imported.name,...resource(imported)}]};
      }else if(target==='far'){
        if(imported.sha256===scene.far?.sha256)throw Error('当前场景已使用此远景文件。');
        if(imported.sha256===scene.sha256)throw Error('请选择与精细模型不同的轻量远景文件。');
        next=withScene({...scene,far:resource(imported)});
        if(scene.far)warning='仅替换当前场景的远景文件。整站标定和设备锚点将保留。';
      }else{
        if(imported.sha256===scene?.sha256)throw Error('所选文件与当前精细模型相同，已保留原标定和锚点。');
        if(zoneId){
          next=withScene({id,name:scene.name,...resource(imported)});
          warning='将替换此分区的精细模型并移除其原远景。整站标定和设备锚点将保留。';
        }else{
          next=zones.length?{...imported,zones}:imported;
          if(model)warning='将清空主模型的远景、整站标定和 '+anchors.size+' 个设备锚点。'+(zones.length?'其余分区保留，请复核坐标系。':'');
        }
      }
      if(siteSize(next)>128*1024*1024)throw Error('本站文件已超过工程 128 MiB 总量上限，请减小文件或移除不需要的模型。');
      const apply=()=>{change(next);showScene(id,target==='far');setSelected('');};
      if(warning)setConfirm({title:'替换现场模型？',text:warning,label:'确认替换',action:apply});
      else apply();
    }catch(reason){if(!signal.aborted)fail(reason);}
    finally{if(!signal.aborted)setBusy('');}
  }
  async function save(){
    if(saveDisabled)return;
    const {signal}=request.current;
    setBusy('正在保存工程草稿…');setProgress(null);setError('');
    try{
      const result=await saveSite({projectId,revisionId,stationId,model,revisionRowVersion:page.revisionRowVersion,
        setupRowVersion:page.setupRowVersion,csrfToken:context.csrfToken,signal,
        onProgress:value=>{if(!signal.aborted)setProgress(value);}});
      if(signal.aborted)return;
      setPage(result);setModel(result.model);void onSaved();
    }catch(reason){if(!signal.aborted)fail(reason);}
    finally{if(!signal.aborted){setBusy('');setProgress(null);}}
  }
  function chooseDevice(id){
    setEquipment(id);setSelected(id?deviceKey(id):'');setPicking('');setProbe(null);
  }
  function pick(value){
    if(!value||!model||busy)return;
    if(!picking){setSelected('');setProbe(value);return;}
    if(preciseLocked)return;
    if(picking==='device'){
      if(!names.has(equipmentId))return;
      change({...model,anchors:[...model.anchors.filter(a=>a.equipmentId!==equipmentId),{equipmentId,point:value}]});
      setSelected(deviceKey(equipmentId));
    }else{
      change({...model,calibration:{...calibration,[picking]:value}});
      setSelected(picking);
    }
  }
  function inspect(id){
    const marker=markers.find(item=>item.id===id);
    if(!marker)return;
    if(picking){pick(marker.point);return;}
    if(marker.tone==='normal'){setQuery('');chooseDevice(id.slice('equipment:'.length));}
    else setSelected(id);
  }
  function removeAnchor(id){
    change({...model,anchors:model.anchors.filter(a=>a.equipmentId!==id)});
  }
  const matches=text=>devices.filter(d=>[d.name,d.code,d.equipmentId].some(value=>value?.toLowerCase().includes(text.toLowerCase().trim())));
  const toggle=target=>{setPicking(picking===target?'':target);setError('');};
  const prompt=picking==='origin'?'原点':picking==='axis'?'方向点':names.get(equipmentId);
  const failure=error||(stale?'设备目录与工程版本不一致，请关闭并刷新配置。':'');
  const uploading=progress?.total>0&&progress.loaded<progress.total;
  const status=uploading?'正在上传 '+sizeText(progress.loaded)+' / '+sizeText(progress.total):
    busy||failure||(!readOnly&&issue)||(dirty?'修改尚未保存':readOnly?'已发布配置 · 只读':'保存后需发布工程，运行页才会更新。');

  return <>
    <Dialog className={'site-editor'+(model?' has-model':'')} title="现场模型" busy={!!busy&&!!page}
      onClose={()=>discardThen(onClose)}
      footer={<><span role={failure?'alert':'status'} className={failure?'se-error':''}>{status}</span>
        {uploading?<progress aria-label="模型上传进度" max={progress.total} value={progress.loaded}/>:
          model&&<small>本站 {zones.length} 个分区 · {sizeText(siteSize(model))}</small>}
        <button type="button" disabled={!!busy&&!!page} onClick={()=>discardThen(onClose)}>关闭窗口</button>
        {!readOnly&&<button type="button" className="ae-primary" disabled={saveDisabled} onClick={save}><Check size={17}/>保存草稿</button>}
      </>}>
      <div className="se-toolbar">
        <label>所属站点<select value={stationId} disabled={!!busy||blocked} onChange={event=>{
          const id=event.target.value;
          discardThen(()=>{setModel(null);setPage(null);setStation(id);});
        }}>{directory.stations.map(station=><option key={station.stationId} value={station.stationId}>{station.name}</option>)}</select></label>
        {model&&<>
          <label>显示场景<select value={zoneId} disabled={!!busy||blocked} onChange={event=>showScene(event.target.value)}>
            <option value="">主模型 · {model.name}</option>
            {zones.map((zone,i)=><option key={zone.id} value={zone.id}>分区 {i+1} · {zone.name}</option>)}
          </select></label>
          {!readOnly&&<label className="se-scene-name">{zoneId?'分区名称':'主模型名称'}
            <input value={scene.name} maxLength={96} disabled={locked}
              onChange={event=>change(withScene({...scene,name:event.target.value}))}/>
          </label>}
        </>}
        {!readOnly&&<>
          <input ref={fileInput} hidden type="file" accept=".glb,model/gltf-binary" aria-label="选择 GLB 文件" disabled={locked}
            onChange={event=>{void chooseFile(event.target.files[0],fileTarget.current);event.target.value='';fileTarget.current='detail';}}/>
          {model&&<>
            <Tooltip content="选择分区的精细 GLB。每站最多 12 个分区，所有文件需使用同一原点、轴向和单位。">
              <button type="button" disabled={locked||zones.length>=12} onClick={()=>openFile('zone')}><Plus size={16}/>新增分区</button>
            </Tooltip>
            <button type="button" disabled={locked} onClick={removeScene}><Trash size={16}/>{zoneId?'移除分区':'移除模型'}</button>
          </>}
        </>}
      </div>
      {!model?<div className="se-empty"><Cube size={40}/>
        <h3>{!page?busy||'现场模型不可用':dirty?'本站模型已移除，等待保存草稿':'本站尚未配置现场模型'}</h3>
        {!readOnly&&page&&<><p>导入单场景、无贴图和动画的静态 GLB 2.0 文件。单文件最多 100 MiB，全工程合计 128 MiB。</p>
          <button type="button" className="ae-primary" disabled={locked} onClick={()=>openFile('detail')}><UploadSimple size={18}/>导入 GLB 模型</button></>}
      </div>:<div className="se-layout">
        <div className="se-preview">
          <div className="se-assets">
            <div role="group" aria-label="预览精度">
              <button disabled={!!busy||blocked} aria-pressed={!far} onClick={()=>showScene(zoneId)}>精细 <span>{sizeText(scene.bytes)}</span></button>
              <button disabled={!scene.far||!!busy||blocked} aria-pressed={far} onClick={()=>showScene(zoneId,true)}>远景 <span>{scene.far?sizeText(scene.far.bytes):'未配置'}</span></button>
            </div>
            {!readOnly&&<>
              <button type="button" disabled={locked} onClick={()=>openFile(far?'far':'detail')}><UploadSimple size={16}/>{far?'替换远景':'替换精细模型'}</button>
              {!scene.far&&<button type="button" disabled={locked} onClick={()=>openFile('far')}><Plus size={16}/>添加远景</button>}
              {far&&<button type="button" disabled={locked} onClick={removeFar}><Trash size={16}/>移除远景</button>}
            </>}
          </div>
          <div className="se-canvas">
            {bytes?<SiteCanvas bytes={bytes} markers={markers} selectedId={selected} onPick={pick} onSelect={inspect}/>:
              <div className="se-loading" role="status">{activePreview?.error||'正在读取并校验模型…'}
                {activePreview?.error&&<button type="button" disabled={blocked||!!busy} onClick={()=>setReload(v=>v+1)}>重新加载</button>}
              </div>}
          </div>
          <div className="se-readout" role="status">
            {picking?<><strong>请在模型表面点选{prompt}</strong><button type="button" onClick={()=>setPicking('')}>取消拾取</button></>:
              coordinates?<><strong>{marker?.label||'临时取点'}</strong><span>东 {coordinates[0].toFixed(3)}　北 {coordinates[1].toFixed(3)}　高 {coordinates[2].toFixed(3)} m</span></>:
              point?'模型坐标（X，Y，Z） '+position(point):'分区独立显示，所有模型须共用原点、轴向和单位。'}
          </div>
        </div>
        <div className="se-settings">
          <h3>两点标定 <span>{far&&!readOnly?'切换到精细模型后可编辑':'整站共享'}</span></h3>
          <div className="se-reference">{references.map(([key,label])=><div key={key}>
            <button type="button" disabled={!calibration[key]} aria-pressed={selected===key} onClick={()=>{setPicking('');setSelected(key);}}>
              <b>{label}</b><span>{position(calibration[key])}</span>
            </button>
            {!readOnly&&<button type="button" disabled={preciseLocked} aria-pressed={picking===key} onClick={()=>toggle(key)}><Crosshair size={16}/>拾取{label}</button>}
          </div>)}</div>
          <div className="se-fields">{fields.map(([key,label],index)=><label key={key}>{label}
            <input type="number" step="any" min={index<3?-1e8:key==='distance'?0.001:0} max={index<3?1e8:key==='distance'?1e6:360}
              disabled={preciseLocked} value={calibration[key]} onChange={event=>change({...model,calibration:{...calibration,[key]:event.target.value===''?'':event.target.valueAsNumber}})}/>
          </label>)}</div>
          <p>东、北、高为原点的现场坐标。方位角从正北顺时针量至原点指向方向点的方位。</p>
          <h3>设备锚点 <span>已关联 {anchors.size} / {devices.length}</span></h3>
          {devices.length?<div className="se-devices">
            <input type="search" placeholder="搜索设备名称、编码或 ID" aria-label="搜索本站设备" value={query} onChange={event=>{
              setQuery(event.target.value);chooseDevice(matches(event.target.value)[0]?.equipmentId||'');
            }}/>
            <select aria-label="选择锚点设备" value={equipmentId} onChange={event=>chooseDevice(event.target.value)}>
              {!equipmentId&&<option value="">没有匹配的设备</option>}
              {matches(query).map(d=><option key={d.equipmentId} value={d.equipmentId}>{anchors.has(d.equipmentId)?'已关联 · ':''}{d.name}（{d.code||d.equipmentId}）</option>)}
            </select>
            {equipmentId&&<span>{anchors.has(equipmentId)?'模型坐标 '+position(anchors.get(equipmentId)):'本设备未关联'}</span>}
            {!readOnly&&<div>
              <Tooltip content={!anchors.has(equipmentId)&&anchors.size>=512?'每站最多 512 个设备锚点':undefined} asChild>
                <button type="button" disabled={preciseLocked||!equipmentId||(!anchors.has(equipmentId)&&anchors.size>=512)} aria-pressed={picking==='device'} onClick={()=>toggle('device')}>
                  <Crosshair size={16}/>{anchors.has(equipmentId)?'重新定位':'设置锚点'}
                </button></Tooltip>
              <button type="button" disabled={preciseLocked||!anchors.has(equipmentId)} onClick={()=>removeAnchor(equipmentId)}>解除关联</button>
            </div>}
          </div>:<p>本站暂无设备。</p>}
          {!readOnly&&model.anchors.filter(a=>!names.has(a.equipmentId)).map(({equipmentId:id})=>
            <button key={id} type="button" disabled={preciseLocked} onClick={()=>removeAnchor(id)}>解除失效锚点 · {id}</button>)}
        </div>
      </div>}
    </Dialog>
    {confirm&&<Dialog title={confirm.title} className="se-confirm" onClose={()=>setConfirm(null)}
      footer={<><button type="button" onClick={()=>setConfirm(null)}>取消</button><button type="button" className="ae-primary" onClick={()=>{setConfirm(null);confirm.action();}}>{confirm.label}</button></>}>
      <p>{confirm.text}</p>
    </Dialog>}
  </>;
}
