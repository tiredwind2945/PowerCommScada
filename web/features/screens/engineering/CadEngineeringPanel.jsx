import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createScreenClient,createAuxiliaryLocationClient} from '../client.mjs';
import {createEquipmentClient} from '../../equipment/client.mjs';
import {createCadWorkerClient} from '../cad-worker-client.mjs';
import {SceneSvg} from '../SceneSvg.jsx';
import NumericField from '../NumericField.jsx';
import {validateScene} from '../model.mjs';
import {semanticEqual} from '../common-selection-value.mjs';
import {fitCadTransform,refitCadScene,cadToScene,isPdfOutlineBackground} from '../cad-background.mjs';
import {fetchEngineeringDrawing,makeCadScene,placeCadEquipment,placeAuxiliaryEquipment,removeCadEquipment,moveCadEquipment} from './cad-engineering.mjs';
import {auxiliaryModules,moduleFor} from '../../auxiliary/model.mjs';
import {projectAuxiliarySnapshot} from '../../auxiliary/projection.mjs';
import {mapMarkerLayout} from '../../auxiliary/map-marker-layout.mjs';
import {AuxiliaryMapMarker} from '../../auxiliary/AuxiliaryMapMarker.jsx';
import {overviewRoomMarkers,locationRoomGroups,roomLocationFrame} from '../../auxiliary/overview-room-markers.mjs';
import {locationMarkers,locationDevicePresentation} from '../../auxiliary/location-presentation.mjs';
import './cad-engineering.css';

export function CadEngineeringPanel({context,drawings=[],onSaved,onPendingChange,workspaceRef,onWorkspaceState,renderWorkspace}) {
  const placement=context.placement===true,readOnly=context.readOnly===true;
  const [editorRoomKey,setEditorRoomKey]=useState(''),[editorModule,setEditorModule]=useState(auxiliaryModules.some(m=>m.id===context.openReference?.module)?context.openReference.module:''),[showLabels,setShowLabels]=useState(false);
  const [placementCatalog,setPlacementCatalog]=useState(null),[provisionalCatalog,setProvisionalCatalog]=useState({});
  const [screenId,setScreenId]=useState(context.openReference?.screenId||''),[screenChoices,setScreenChoices]=useState([]);
  const manualFloor=useRef(null);
  const [positionHistory,setPositionHistory]=useState([]);
  // The shared editor already loads and bounds the whole location catalog to
  // 16 MiB. Reuse that snapshot for room choices on different floors. Only
  // the edited element arrays diverge until the ordinary draft save.
  const floors=useRef(new Map()),editedFloors=useRef(new Map());
  const floorScene=id=>editedFloors.current.get(id)||floors.current.get(id)?.scene;
  function displayFloor(next){
    setScene(next);
    setPlacementCatalog(old=>({...old,[next.screenId]:next.elements.filter(e=>e.equipmentId).map(e=>e.equipmentId)}));
    setProvisionalCatalog(old=>({...old,[next.screenId]:next.elements.filter(e=>e.equipmentId&&e.placementStatus==='provisional').map(e=>e.equipmentId)}));
  }
  const entryFloor=useRef(workspaceRef&&context.openReference?.screenId);
  const [fileId,setFileId]=useState(drawings[0]?.fileId||''),[scene,setScene]=useState(null),[directory,setDirectory]=useState(null),[points,setPoints]=useState([]);
  const [busy,setBusy]=useState(false),[dirty,setDirty]=useState(false),[blocked,setBlocked]=useState(false),[message,setMessage]=useState(''),[failure,setFailure]=useState(false);
  const [metadata,setMetadata]=useState(null),[layers,setLayers]=useState([]),[bounds,setBounds]=useState(['','','','']),[confirmed,setConfirmed]=useState(false),[units,setUnits]=useState('relative');
  const [stationId,setStation]=useState(''),[areaId,setArea]=useState(''),[name,setName]=useState(''),[deviceId,setDevice]=useState(''),[position,setPosition]=useState({x:120,y:120});
  const [zoom,setZoom]=useState('fit'),[fitZoom,setFitZoom]=useState(.5);const canvas=useRef(null);
  const worker=useRef(null),serial=useRef(0),controller=useRef(null),versions=useRef({screen:'0',revision:'0'}),storedScene=useRef(null),drag=useRef(null),mounted=useRef(true),callbacks=useRef({context,onSaved,onPendingChange}),busyRef=useRef(false);
  callbacks.current={context,onSaved,onPendingChange};
  const file=drawings.find(f=>f.fileId===fileId),client=useMemo(()=>(context.business==='auxiliary'?createAuxiliaryLocationClient:createScreenClient)(context),[context.business,context.projectId,context.revisionId,context.csrfToken]);
  const schematic=placement&&scene?.cadBackground?.plan.layers.some(layer=>['pdf:schematic-v2','pdf:source-v3'].includes(layer.name));
  const cadOutlineOnly=placement&&isPdfOutlineBackground(scene?.cadBackground);
  useEffect(()=>{setShowLabels(!!scene?.cadBackground?.plan.layers.some(layer=>layer.name==='pdf:source-v3'));},[scene?.screenId]);
  const sourcePreview=placement&&scene?.resources?.find(r=>r.id===scene.screenId+'-ref'&&r.mediaType==='image/jpeg');
  const markerModels=useMemo(()=>new Map(directory?projectAuxiliarySnapshot({directory,revisionId:context.revisionId,preview:true}).devices.map(d=>[d.id,d]):[]),[directory,context.revisionId]);
  useEffect(()=>{callbacks.current.onPendingChange?.(busy||dirty||blocked);},[busy,dirty,blocked]);
  useEffect(()=>{mounted.current=true;return()=>{mounted.current=false;++serial.current;controller.current?.abort();worker.current?.close();callbacks.current.onPendingChange?.(false);};},[]);
  useEffect(()=>{if(!scene||!canvas.current)return;const element=canvas.current;const update=()=>setFitZoom(Math.max(.1,Math.min(1,(element.clientWidth-4)/scene.width)));const observer=new ResizeObserver(update);observer.observe(element);update();return()=>observer.disconnect();},[!!scene,scene?.width]);
  function error(error){if(!mounted.current)return;if([401,403].includes(error.status)){setScene(null);setDirectory(null);setPoints([]);}setFailure(true);setMessage(error.message||'CAD 操作未完成。');if(error.status===401)callbacks.current.context.onSessionExpired?.();}
  function begin(){busyRef.current=true;setBusy(true);setFailure(false);}
  function finish(){if(mounted.current){busyRef.current=false;setBusy(false);}}
  async function load(){
    if((!placement&&!file)||busyRef.current)return;
    setPositionHistory([]);
    floors.current.clear();editedFloors.current.clear();
    begin();const token=++serial.current;controller.current?.abort();worker.current?.close();const abort=new AbortController();controller.current=abort;
    setPlacementCatalog(null);setScene(null);setDirectory(null);setPoints([]);setMetadata(null);setEditorRoomKey('');setDirty(false);setBlocked(false);setMessage(placement?'正在读取对应画面与设备目录…':'正在读取工程原图和设备目录…');
    try{
      const [original,list,devices]=await Promise.all([placement?null:fetchEngineeringDrawing({...context,file,signal:abort.signal}),client.list(readOnly,abort.signal),readOnly?createEquipmentClient(context).published(abort.signal):createEquipmentClient(context).draft(abort.signal)]);
      if(!readOnly&&list.revisionRowVersion!==devices.revisionRowVersion)throw Error('工程读取期间发生变化，请重新读取。');
      if(list.revisionId!==context.revisionId||devices.revisionId!==context.revisionId)throw Error('当前工程版本已变化，请返回工程概况重新读取。');
      if(placement){
        setScreenChoices(list.screens);
        let summary=list.screens.find(s=>s.screenId===screenId),stored=null;
        if(screenId&&!summary)throw Error('目标位置图在当前版本中不存在，请从当前画面目录重新选择。');
        if(!summary&&context.openReference?.equipmentId){
          let bytes=0;
          for(const item of list.screens){const body=await client.get(item.screenId,readOnly,abort.signal);bytes+=new TextEncoder().encode(JSON.stringify(body.scene)).length;if(bytes>16*1024*1024)throw Error('位置图查找超过16MiB，请明确选择目标画面。');if(body.revisionId!==context.revisionId||(!readOnly&&body.revisionRowVersion!==list.revisionRowVersion))throw Error('位置图读取期间工程版本已变化。');if(body.scene.elements.some(e=>e.equipmentId===context.openReference.equipmentId)){summary=item;stored=body;break;}}
        }
        if(!summary&&(workspaceRef||!context.openReference?.equipmentId))summary=list.screens[0];
        if(summary&&!stored)stored=await client.get(summary.screenId,readOnly,abort.signal);
        if(stored&&(stored.revisionId!==context.revisionId||(!readOnly&&stored.revisionRowVersion!==list.revisionRowVersion)))throw Error('位置图读取期间工程版本已变化。');
        let catalog=null;const provisional={},entries=new Map();
        if(workspaceRef){
          catalog={};let bytes=0;
          for(const item of list.screens){const entry=stored?.scene.screenId===item.screenId?stored:await client.get(item.screenId,readOnly,abort.signal);bytes+=new TextEncoder().encode(JSON.stringify(entry.scene)).length;if(bytes>16*1024*1024)throw Error('位置图目录超过16MiB，无法完整核验定位统计。');if(entry.revisionId!==context.revisionId||(!readOnly&&entry.revisionRowVersion!==list.revisionRowVersion))throw Error('位置图目录版本已变化，请重新读取。');entries.set(item.screenId,entry);catalog[item.screenId]=entry.scene.elements.filter(e=>e.equipmentId).map(e=>e.equipmentId);provisional[item.screenId]=entry.scene.elements.filter(e=>e.equipmentId&&e.placementStatus==='provisional').map(e=>e.equipmentId);}
        }
        if(!mounted.current||token!==serial.current)return;
        if(entryFloor.current&&entryFloor.current===stored?.scene.screenId){
          manualFloor.current={screenId:entryFloor.current,equipmentId:callbacks.current.context.sharedEquipmentId};
          entryFloor.current=null;
        }
        floors.current=entries;
        setPlacementCatalog(catalog);setProvisionalCatalog(provisional);
        setScreenChoices(list.screens);setDirectory(devices.directory);setScene(stored?.scene||null);storedScene.current=stored?.scene||null;versions.current={screen:stored?.rowVersion||'0',revision:list.revisionRowVersion};
        const selected=devices.directory.equipment.find(d=>d.equipmentId===context.openReference?.equipmentId),anchor=stored?.scene.elements.find(e=>e.equipmentId===selected?.equipmentId);
        setStation(selected?.stationId||stored?.scene.cadBackground?.stationId||devices.directory.stations[0]?.stationId||'');setArea('');setDevice(selected?.equipmentId||'');if(anchor)setPosition({x:anchor.x,y:anchor.y});
        setMessage(!stored?(list.screens.length?'此设备尚未关联位置，请选择目标画面；开始编辑后可放置整台设备。':'尚无位置图，请先从工程图纸生成位置底图；常规设备卡片无需定位也可使用。'):context.openReference?.equipmentId&&!selected?'原设备在当前目录中不存在，请核对工程与版本。':readOnly?'已定位到当前已发布画面。开始编辑后可移动设备，保存草稿并发布后生效。':'已读取设备位置草稿；可拖动设备或输入坐标，不需要逐图元编辑。');
        // Placement references whole devices; their authoritative point bindings
        // stay in the equipment directory and do not need a second point scan.
        return;
      }

      if(!readOnly&&list.revisionRowVersion!==devices.revisionRowVersion)throw Error('工程读取期间发生变化，请重新读取。');
      const summary=placement?null:list.screens.find(s=>s.cadSourceFileId===file.fileId),stored=summary?await client.get(summary.screenId,false,abort.signal):null;
      if(stored&&stored.revisionRowVersion!==list.revisionRowVersion)throw Error('画面读取期间发生变化，请重新读取。');
      const all=[];let cursor='';do{const page=await client.points({afterPointId:cursor,signal:abort.signal});if(page.revisionRowVersion!==list.revisionRowVersion)throw Error('点位读取期间发生变化，请重新读取。');all.push(...page.points);cursor=page.nextAfterPointId||'';if(all.length>2000)throw Error('CAD 定位点目录超过本轮 2000 点预算。');}while(cursor);
      if(placement){if(mounted.current&&token===serial.current)setPoints(all);return;}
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
  useEffect(()=>{void load();},[fileId,screenId,context.projectId,context.revisionId,readOnly]);
  function change(next,id,room=null){
    const errors=validateScene(next);if(errors.length)throw Error(errors[0]);
    if(renderWorkspace&&id){
      // Keep at most 20 local edits, without copying PDF resources.
      const screenId=next.screenId,previous=floorScene(screenId)||scene;
      const step={id,screenId,elements:previous.elements,dirty:editedFloors.current.has(screenId),room};
      setPositionHistory(history=>[...history.slice(-19),step]);
      editedFloors.current.set(screenId,next);
      displayFloor(next);
    }else setScene(next);
    setDirty(true);setFailure(false);setMessage('修改尚未保存，发布前请保存底图与定位。');
  }
  function placeInRoom(id,target,room){
    if(locked||busyRef.current||!placement||!renderWorkspace||!context.canPositionEquipment?.(id,false,room))return false;
    const selected=directory?.equipment.find(d=>d.equipmentId===id);
    const floor=floorScene(target.screenId);
    if(!selected||!floor||Array.from(floors.current.keys()).some(key=>floorScene(key).elements.some(e=>e.equipmentId===id)))return false;
    try{
      const next=placeAuxiliaryEquipment(floor,selected,target.point);
      next.elements.at(-1).placementStatus='automatic';
      change(next,id,room);
      return true;
    }catch(e){error(e);return false;}
  }
  function undoPosition(){
    const step=positionHistory.at(-1);
    if(!step||!scene||locked||!context.canUndoPosition)return;
    const current=floorScene(step.screenId)||scene;
    const restored={...current,elements:step.elements};
    if(step.dirty)editedFloors.current.set(step.screenId,restored);
    else editedFloors.current.delete(step.screenId);
    displayFloor(restored);setDirty(editedFloors.current.size>0);setFailure(false);
    setPositionHistory(history=>history.slice(0,-1));
    context.onPositionUndone(step.id,step.room);
  }
  async function convert(){
    if(busyRef.current||!worker.current||!confirmed)return;
    begin();try{
      const options={layers};if(bounds.some(v=>v!=='')){if(bounds.some(v=>v===''))throw Error('裁剪范围需要完整填写四个坐标。');options.bounds=bounds.map(Number);}
      const plan=await worker.current.parse(options);if(metadata.units==='relative')plan.units=units;
      const next=makeCadScene({projectId:context.projectId,file,plan,stationId,areaId,name,existing:scene,unitsConfirmed:confirmed});change(next);
      setMessage('底图已转换，请核对预览并定位设备；保存后进入工程草稿。');
    }catch(e){error(e);}finally{finish();}
  }
  async function saveFloor(candidate,expected,original,coordinated){
      if(coordinated){
        const latest=await client.get(candidate.screenId,false);
        if(latest.revisionRowVersion!==expected.revision||latest.rowVersion!==expected.screen||!semanticEqual(latest.scene,original))
          throw Object.assign(Error('位置图版本已变化，请重新读取后核对。'),{status:409});
      }
      let saved;
      try{saved=await client.save(candidate,expected.screen,expected.revision);}
      catch(e){if(![0,502,503,504].includes(e.status))throw e;
        try{const found=await client.get(candidate.screenId,false);if(found.rowVersion!==(BigInt(expected.screen)+1n).toString()||!semanticEqual(found.scene,candidate))throw Error('画面保存结果仍待核验。');saved=found;}
        catch{setBlocked(true);throw Error('保存结果待核验；请重新读取同一画面，不要重复保存。');}}
      return saved;
  }
  async function save(expectedRevisionRowVersion,coordinated=false){
    if(!scene||!dirty||busyRef.current||blocked||context.locked&&!(coordinated&&context.canCoordinateSave)||readOnly)return;
    begin();
    const changes=coordinated&&editedFloors.current.size?[...editedFloors.current.values()]:[scene];
    let revision=expectedRevisionRowVersion||versions.current.revision,saved;
    try{
      for(const candidate of changes){
        if(!mounted.current)return;
        const entry=floors.current.get(candidate.screenId);
        const expected={revision,screen:entry?.rowVersion||versions.current.screen};
        saved=await saveFloor(candidate,expected,entry?.scene||storedScene.current,!!expectedRevisionRowVersion);
        if(!mounted.current)return;
        // Carry forward only the confirmed revision. On failure do not replay
        // an acknowledged floor, or proceed with the remaining ones.
        revision=saved.revisionRowVersion;
        if(entry)floors.current.set(candidate.screenId,saved);
        editedFloors.current.delete(candidate.screenId);
        if(candidate.screenId===scene.screenId){
          versions.current={screen:saved.rowVersion,revision};setScene(saved.scene);storedScene.current=saved.scene;
        }
        setPositionHistory([]);
        await callbacks.current.onSaved?.(saved);
      }
      setDirty(false);
      setMessage(placement?'设备位置已保存到工程草稿，发布后在运行页显示。':'底图与设备位置已保存到工程草稿，发布后在运行页显示。');
      return saved;
    }catch(e){if(e.status===409)setBlocked(true);error(e);}finally{finish();}
  }
  const locked=busy||blocked||context.locked||readOnly;
  const scopedDevices=directory?.equipment.filter(d=>d.stationId===stationId&&(!areaId||d.areaId===areaId)&&(!placement||!editorModule||moduleFor(d)===editorModule))||[];
  const located=new Set(scene?.elements.filter(e=>e.equipmentId).map(e=>e.equipmentId)||[]),device=directory?.equipment.find(d=>d.equipmentId===deviceId);
  const editorMarkers=scene&&!renderWorkspace?locationMarkers(scene,scopedDevices):[];
  const editorGroups=scene&&!renderWorkspace?overviewRoomMarkers(scene,editorMarkers,markerModels):[];
  const editorRooms=locationRoomGroups(editorGroups),editorRoom=editorRooms.find(room=>room.key===editorRoomKey);
  const inRoom=new Set(editorRoom?.equipmentIds||editorMarkers.map(m=>m.equipmentId));
  const devices=placement?scopedDevices.filter(d=>located.has(d.equipmentId)&&inRoom.has(d.equipmentId)):scopedDevices;
  const otherDevices=placement?scopedDevices.filter(d=>!located.has(d.equipmentId)):[];
  const visibleEditorMarkers=editorMarkers.filter(marker=>inRoom.has(marker.equipmentId));
  const editorFrame=scene?roomLocationFrame(scene,editorRoom?.room,visibleEditorMarkers):null;
  const displayZoom=scene?(zoom==='fit'?Math.max(.1,Math.min(editorRoom||scene.cadBackground?.plan.layers.some(layer=>layer.name==='pdf:compact-v1')?2:1,fitZoom*scene.width/editorFrame.width,640/editorFrame.height)):Number(zoom)):1;
  const iconOffsets=scene?mapMarkerLayout(visibleEditorMarkers,displayZoom,scene.width,scene.height):new Map();
  function selectEditorDevice(d){setDevice(d.equipmentId);const element=scene.elements.find(e=>e.equipmentId===d.equipmentId);if(element){setPosition({x:element.x,y:element.y});const room=editorRooms.find(r=>r.equipmentIds.includes(d.equipmentId));if(room)setEditorRoomKey(room.key);}}
  function directoryButton(d){return <button key={d.equipmentId} type="button" draggable={!locked} disabled={busy||blocked} aria-pressed={deviceId===d.equipmentId} onClick={()=>selectEditorDevice(d)} onDragStart={e=>{setDevice(d.equipmentId);e.dataTransfer.setData('application/x-powercomm-equipment',d.equipmentId);}}>{d.name}<small>{scene.elements.some(e=>e.equipmentId===d.equipmentId&&e.placementStatus==='provisional')?'临时位置 · 待调整':located.has(d.equipmentId)?'已定位':'待定位'} · {d.pointBindings.length} 个绑定点</small></button>;}
  function canPosition(id,draggingMarker=false){return callbacks.current.context.canPositionEquipment?.(id,draggingMarker)??true;}
  function place(id,p){if(locked||!scene||!canPosition(id))return;try{const selected=directory.equipment.find(d=>d.equipmentId===id);if(!selected)throw Error('请从当前工程设备目录选择设备。');
    const existing=scene.elements.find(e=>e.equipmentId===id);
    if(!existing||existing.x!==p.x||existing.y!==p.y||existing.placementStatus==='provisional'){
      change(existing?moveCadEquipment(scene,id,p.x-existing.x,p.y-existing.y):placement?placeAuxiliaryEquipment(scene,selected,p):placeCadEquipment(scene,selected,points,p),id);
    }
    setDevice(id);setPosition(p);
    const current=callbacks.current.context;
    if(placement&&current.onPositionPlaced?.(id))return;
    if(current.sharedEquipmentId!==id)current.onEquipmentSelected?.(id);
  }catch(e){error(e);}}
  function svgPoint(event){const svg=event.currentTarget.tagName.toLowerCase()==='svg'?event.currentTarget:event.currentTarget.querySelector('svg');const matrix=svg?.getScreenCTM();if(!matrix)throw Error('画布尚未就绪。');const p=svg.createSVGPoint();p.x=event.clientX;p.y=event.clientY;const q=p.matrixTransform(matrix.inverse());return {x:Math.max(0,Math.min(scene.width-40,q.x)),y:Math.max(0,Math.min(scene.height-40,q.y))};}
  function pointer(event,element){if(busy||blocked||!element.equipmentId)return;event.preventDefault();event.stopPropagation();setDevice(element.equipmentId);callbacks.current.context.onEquipmentSelected?.(element.equipmentId);const anchor=scene.elements.find(e=>e.equipmentId===element.equipmentId);setPosition({x:anchor.x,y:anchor.y});if(event.type!=='pointerdown'||locked||!canPosition(element.equipmentId,true))return;const svg=event.currentTarget.ownerSVGElement||canvas.current?.querySelector('svg');if(!svg)return;const p=svg.createSVGPoint();p.x=event.clientX;p.y=event.clientY;const q=p.matrixTransform(svg.getScreenCTM().inverse());drag.current={start:q,scene,id:element.equipmentId};svg.setPointerCapture(event.pointerId);}
  function dragMove(event){if(!drag.current||locked||!canPosition(drag.current.id,true))return;try{const p=svgPoint(event),d=drag.current,next=moveCadEquipment(d.scene,d.id,p.x-d.start.x,p.y-d.start.y);change(next);const anchor=next.elements.find(e=>e.equipmentId===d.id);setPosition({x:Math.round(anchor.x*10)/10,y:Math.round(anchor.y*10)/10});}catch(e){drag.current=null;error(e);}}
  const outside=scene?.cadBackground&&[scene.cadBackground.plan.bounds.slice(0,2),scene.cadBackground.plan.bounds.slice(2)].map(p=>cadToScene(p,scene.cadBackground.transform)).some(p=>p.x<0||p.x>scene.width||p.y<0||p.y>scene.height);
  function chooseFloor(id){
    // Keep this floor until the user selects a different device.
    manualFloor.current=id?{screenId:id,equipmentId:context.sharedEquipmentId}:null;
    if(id===screenId&&id!==scene?.screenId)void load();
    else setScreenId(id);
  }
  useEffect(()=>{
    const id=context.sharedEquipmentId;
    if(manualFloor.current?.equipmentId!==id)manualFloor.current=null;
    if(context.sharedEquipmentSelection&&!id){setDevice('');return;}
    if(!id||!directory||!scene)return;
    const selected=directory.equipment.find(d=>d.equipmentId===id);
    if(!selected)return;
    const target=Object.entries(placementCatalog||{}).find(([,ids])=>ids.includes(id))?.[0];
    if(target&&target!==scene.screenId&&!dirty){
      if(manualFloor.current?.screenId===scene.screenId)setDevice('');
      else if(target===screenId)void load();
      else setScreenId(target);
      return;
    }
    setStation(selected.stationId);setEditorModule('');setEditorRoomKey('');selectEditorDevice(selected);
  },[context.sharedEquipmentSelection,context.sharedEquipmentId,directory,scene?.screenId,dirty]);
  useEffect(()=>{
    if(!onWorkspaceState)return;
    // The open floor can contain unsaved moves, additions or removals.
    const placed={...placementCatalog},provisional={...provisionalCatalog};
    if(scene){
      const elements=scene.elements.filter(e=>e.equipmentId);
      placed[scene.screenId]=elements.map(e=>e.equipmentId);
      provisional[scene.screenId]=elements.filter(e=>e.placementStatus==='provisional').map(e=>e.equipmentId);
    }
    onWorkspaceState({dirty,busy,blocked,failure,scene,screenChoices,markerModels,placed,
      loaded:!!directory&&placementCatalog!==null,locatedIds:Object.values(placed).flat(),provisionalIds:Object.values(provisional).flat()});
  },[dirty,busy,blocked,failure,scene,screenChoices,directory,placementCatalog,provisionalCatalog,markerModels,onWorkspaceState]);
  const mapCanvas = !renderWorkspace&&scene&&<div className="cad-canvas" data-cad-outline={cadOutlineOnly||undefined} ref={canvas} onDragOver={e=>e.preventDefault()} onDrop={e=>{e.preventDefault();place(e.dataTransfer.getData('application/x-powercomm-equipment'),svgPoint(e));}} onPointerMove={dragMove} onPointerUp={()=>{drag.current=null;}} onPointerCancel={()=>{drag.current=null;}}>
        {schematic?<div className="cad-room-window" style={{width:editorFrame.width*displayZoom,height:editorFrame.height*displayZoom}}><div className="aux-app aux-native cad-prototype-plan" data-theme="light" style={{width:scene.width*displayZoom,height:scene.height*displayZoom,position:'absolute',left:-editorFrame.x*displayZoom,top:-editorFrame.y*displayZoom}}><div className="site-plan aux-location-plan" data-compact-markers={!showLabels?'true':undefined} style={{width:'100%',height:'100%',minHeight:0,maxHeight:'none',maxWidth:'none',aspectRatio:'auto',margin:0}}>
          <SceneSvg scene={{...scene,elements:scene.elements.filter(e=>!e.equipmentId)}} zoom={displayZoom} cadOutlineOnly={cadOutlineOnly} onCanvasPointer={e=>{if(deviceId&&!located.has(deviceId))place(deviceId,svgPoint(e));}}/>
          {visibleEditorMarkers.map(marker=>{const model=markerModels.get(marker.equipmentId);if(!model)return null;const view=locationDevicePresentation(model),element=scene.elements.find(e=>e.equipmentId===marker.equipmentId);return <AuxiliaryMapMarker key={marker.key} marker={marker} offset={iconOffsets.get(marker.key)} device={model} view={{...view,readings:[]}} x={marker.x/scene.width*100} y={marker.y/scene.height*100} chosen={deviceId===marker.equipmentId} onPointerDown={e=>pointer(e,element)} onClick={e=>pointer(e,element)}/>;})}
        </div></div></div>:<SceneSvg scene={{...scene,elements:scene.elements.filter(e=>!placement||!e.equipmentId||inRoom.has(e.equipmentId))}} isElementInteractive={element=>!!element.equipmentId} zoom={zoom==='fit'?fitZoom:Number(zoom)} cadOutlineOnly={cadOutlineOnly} selection={scene.elements.filter(e=>e.equipmentId===deviceId).map(e=>e.id)} onElementPointer={pointer} onCanvasPointer={e=>{if(deviceId&&!located.has(deviceId))place(deviceId,svgPoint(e));}}/>}
      </div>;
  const deviceScreenId=located.has(context.sharedEquipmentId)?scene.screenId:
    Object.entries(placementCatalog||{}).find(([key,ids])=>key!==scene?.screenId&&ids.includes(context.sharedEquipmentId))?.[0];
  const workspace={scene,directory,markerModels,deviceScreenId,screenChoices,device,deviceId,position,zoom,showLabels,locked,busy,dirty,blocked,message,failure,mapCanvas,editorRooms,editorRoom,screenId,chooseFloor,setEditorRoomKey,setZoom,setShowLabels,setPosition,place,change,located,
    roomScenes:()=>Array.from(floors.current.keys(),floorScene),placeInRoom,
    undoPosition:positionHistory.length&&context.canUndoPosition&&!locked?undoPosition:null,
    save:version=>save(version,true),load};
  if(workspaceRef)workspaceRef.current=workspace;
  if(renderWorkspace)return renderWorkspace(workspace);
  return <section className="cad-engineering" aria-label={placement?'设备位置配置':'CAD 底图与设备定位'}>
    <div className="ps-preview-bar"><h2>{placement?'设备位置配置':'CAD 底图与设备定位'}</h2><div><button type="button" disabled={busy||context.locked} onClick={()=>void load()}>{dirty&&!blocked?'放弃未保存修改并重新读取':'重新读取并核对'}</button><button type="button" className="ps-primary" disabled={locked||!dirty||!scene} onClick={()=>void save()}>{placement?'保存设备位置草稿':'保存底图与定位'}</button></div></div>
    <p className={failure?'ps-message ps-error':'ps-message'} role={failure?'alert':'status'}>{message}</p>
    {placement?<div className="ps-grid"><label>位置画面<select aria-label="配置位置画面" value={scene?.screenId||screenId} disabled={busy||dirty||blocked} onChange={e=>setScreenId(e.target.value)}><option value="">选择位置画面</option>{screenChoices.map(s=><option key={s.screenId} value={s.screenId}>{s.name}</option>)}</select></label><label>设备站点<select value={stationId} disabled={busy||dirty||blocked} onChange={e=>{setStation(e.target.value);setArea('');setDevice('');}}>{directory?.stations.map(s=><option key={s.stationId} value={s.stationId}>{s.name}</option>)}</select></label></div>:<div className="ps-grid"><label>工程 CAD 原图<select value={fileId} disabled={busy||dirty||blocked} onChange={e=>setFileId(e.target.value)}>{drawings.map(f=><option key={f.fileId} value={f.fileId}>{f.name}</option>)}</select></label><label>画面名称<input value={name} maxLength={128} disabled={locked} onChange={e=>{setName(e.target.value);if(scene)change({...scene,name:e.target.value});}}/></label></div>}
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
    {scene&&<><div className="ps-toolbar cad-density-toolbar">
      {placement&&<><label>设备模块<select aria-label="布点设备模块" value={editorModule} onChange={e=>{setEditorModule(e.target.value);setEditorRoomKey('');}}><option value="">全部模块</option>{auxiliaryModules.filter(m=>directory.equipment.some(d=>moduleFor(d)===m.id)).map(m=><option key={m.id} value={m.id}>{m.label}</option>)}</select></label>
      <label>房间<select aria-label="布点房间" value={editorRoom?.key||''} onChange={e=>setEditorRoomKey(e.target.value)}><option value="">当前整层</option>{editorRooms.map((room,index)=><option key={room.key} value={room.key}>{room.name}{editorRooms.filter(r=>r.name===room.name).length>1?`（${index+1}）`:''} · {room.equipmentIds.length} 台</option>)}</select></label>
      <label className="cad-label-toggle"><input type="checkbox" checked={showLabels} onChange={e=>setShowLabels(e.target.checked)}/>显示编号</label></>}
      <label>底图缩放<select value={zoom} onChange={e=>setZoom(e.target.value)}><option value="fit">适应画布</option>{[.5,.75,1,1.5].map(n=><option key={n} value={String(n)}>{n*100}%</option>)}</select></label></div>
      {sourcePreview&&<details className="cad-source-preview"><summary>PDF 原图对照</summary><img alt="当前楼层PDF原图" src={'data:image/jpeg;base64,'+sourcePreview.dataBase64} style={{display:'block',maxWidth:'100%',maxHeight:700,objectFit:'contain',margin:'12px auto'}}/></details>}
      <div className="cad-workbench"><aside aria-label="待定位设备"><h3>设备目录</h3><p>当前画面 {located.size} 台设备，{new Set(scene.elements.filter(e=>e.placementStatus==='provisional').map(e=>e.equipmentId)).size} 台为临时位置。拖动调整后保存到工程草稿。</p>{placement&&<p>当前范围 {devices.length} 台 · {editorRoom?.name||'当前整层'}</p>}{devices.map(directoryButton)}{!devices.length&&<p>当前范围尚无设备。</p>}{otherDevices.length>0&&<details className="cad-other-devices"><summary>其他画面及未定位设备（{otherDevices.length}）</summary>{otherDevices.map(directoryButton)}</details>}</aside>
      {mapCanvas}</div>
      {outside&&<p role="alert">更新后的部分底图超出当前画布，可重新适配画布，或收窄图层 / 裁剪范围。</p>}
      <div className="ps-grid"><label>定位 X<input type="number" min="0" max="10000" value={position.x} disabled={locked} onChange={e=>setPosition({...position,x:Number(e.target.value)})}/></label><label>定位 Y<input type="number" min="0" max="10000" value={position.y} disabled={locked} onChange={e=>setPosition({...position,y:Number(e.target.value)})}/></label><button type="button" disabled={locked||!device} onClick={()=>place(deviceId,position)}>定位 / 移动所选设备</button><button type="button" disabled={locked||!located.has(deviceId)} onClick={()=>{change(removeCadEquipment(scene,deviceId));}}>移除所选设备图元</button></div>
      <p>移动、移除图元只修改当前画面位置。设备目录、逻辑点身份及已发布配置保持各自版本。</p>
      {!!scene.cadBackground?.plan.warnings.length&&<details><summary>CAD 转换提示（{scene.cadBackground.plan.warnings.length}）</summary>{scene.cadBackground.plan.warnings.map((w,n)=><p key={n}>{w}</p>)}</details>}
    </>}
  </section>;
}
