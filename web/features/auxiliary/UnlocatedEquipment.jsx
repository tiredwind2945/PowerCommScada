import React,{useEffect,useRef,useState} from 'react';
import {createPortal} from 'react-dom';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {createEngineeringWorkflow} from '../project/workflow.mjs';
import {SceneSvg} from '../screens/SceneSvg.jsx';
import {createAuxiliaryLocationClient} from '../screens/client.mjs';
import {isPdfOutlineBackground} from '../screens/cad-background.mjs';
import {placeAuxiliaryEquipment} from '../screens/engineering/cad-engineering.mjs';
import {sceneCanvasHeight} from '../screens/scene-viewport.mjs';
import {semanticEqual} from '../screens/common-selection-value.mjs';
import {loadLocationCatalog} from './location-model.mjs';

export function UnlocatedEquipment({devices,models,access,projectId,revisionId,screenId,preferredDraftId,onLocated,onSessionExpired}){
  const [queue,setQueue]=useState([]);
  function confirmLocation(device,screen,marker,draft){
    onLocated(device.equipmentId,screen,marker,draft);
    setQueue(current=>current.slice(1));
  }
  return <>{devices.length>0&&<details className="aux-directory-room">
    <summary>未定位设备 <span>{devices.length} 台</span></summary>
    {devices.map((device,index)=><button type="button" className="device-side-item" key={device.equipmentId} disabled={!access}
      title={access?undefined:'需要设备编辑权限'} onClick={()=>setQueue([...devices.slice(index),...devices.slice(0,index)])}>
      <span className="device-side-copy"><strong>{models.get(device.equipmentId)?.displayName||device.name}</strong></span>
    </button>)}
  </details>}
    {queue.length>0&&access&&createPortal(<PlacementDialog access={access} projectId={projectId} revisionId={revisionId}
      screenId={screenId} preferredDraftId={preferredDraftId} device={queue[0]} name={models.get(queue[0].equipmentId)?.displayName||queue[0].name}
      remaining={queue.length} onClose={()=>setQueue([])} onLocated={confirmLocation} onSessionExpired={onSessionExpired}/>,document.body)}
  </>;
}

function PlacementDialog({access,projectId,revisionId,screenId,preferredDraftId,device,name,remaining,onClose,onLocated,onSessionExpired}){
  const [draftList,setDraftList]=useState(null),[draftId,setDraftId]=useState(preferredDraftId||''),[drawings,setDrawings]=useState([]);
  const [selected,setSelected]=useState(screenId||''),[point,setPoint]=useState(null);
  const [busy,setBusy]=useState(true),[error,setError]=useState(''),[blocked,setBlocked]=useState(false);
  const active=useRef(null),working=useRef(false);
  const choices=drawings.filter(item=>!item.overBudget&&item.scene.cadBackground?.stationId===device.stationId);
  const drawing=choices.find(item=>item.screenId===selected)||choices[0];
  const existing=draftId&&drawings.find(item=>item.equipmentIds.includes(device.equipmentId));
  const scene=drawing?.scene,height=scene?sceneCanvasHeight(scene,true):0;

  function locationClient(revision){return createAuxiliaryLocationClient({...access,projectId,revisionId:revision});}
  function workflow(signal){return createEngineeringWorkflow({...access,projectId,isCurrent:()=>!signal.aborted});}
  async function readDrawings(revision,signal){
    const records=await loadLocationCatalog(locationClient(revision||revisionId),revision||revisionId,signal,{retainScenes:true,published:!revision});
    signal.throwIfAborted();
    return records;
  }
  async function perform(action){
    if(working.current)return;
    const signal=active.current.signal;
    working.current=true;setBusy(true);setError('');
    try{await action(signal);}
    catch(failure){
      if(signal.aborted)return;
      setError(failure.message||'定位未完成，请重新读取。');
      if(failure.status===401)onSessionExpired?.();
    }finally{if(!signal.aborted){working.current=false;setBusy(false);}}
  }
  function reload(){
    void perform(async signal=>{
      setPoint(null);setDrawings([]);
      const list=await workflow(signal).listDrafts();
      if(list.activeRevisionId!==revisionId)throw Error('已发布版本已变化，请刷新监控后重新定位。');
      setDraftList(list);
      const previous=list.drafts.find(draft=>draft.revisionId===draftId);
      const revision=previous?.revisionId||(list.drafts.length===1&&!list.nextBeforeRevisionNumber?list.drafts[0].revisionId:'');
      setDraftId(revision);
      if(revision||!list.drafts.length)setDrawings(await readDrawings(revision,signal));
      setBlocked(false);
    });
  }
  useEffect(()=>{
    const controller=new AbortController();active.current=controller;working.current=false;
    reload();
    return()=>controller.abort();
  },[]);
  useEffect(()=>{
    if(!busy&&existing&&!blocked){
      const marker=existing.scene.elements.find(item=>item.equipmentId===device.equipmentId);
      onLocated(device,existing.screenId,marker,draftId);
    }
  },[busy,blocked,existing,device.equipmentId]);
  function selectDraft(revision){
    setDraftId(revision);setPoint(null);setDrawings([]);
    if(revision)void perform(async signal=>setDrawings(await readDrawings(revision,signal)));
  }
  function pickPoint(event){
    if(busy||blocked||event.button!==0)return;
    const svg=event.currentTarget,matrix=svg.getScreenCTM();
    if(!matrix)return;
    const cursor=svg.createSVGPoint();cursor.x=event.clientX;cursor.y=event.clientY;
    const position=cursor.matrixTransform(matrix.inverse());
    if(position.x<0||position.y<0||position.x>scene.width||position.y>scene.height)return;
    setPoint({x:Math.max(0,Math.min(scene.width-22,position.x-11)),y:Math.max(0,Math.min(scene.height-22,position.y-11))});
  }
  function confirm(){
    if(!point||!drawing||working.current||blocked||!draftList||existing)return;
    void perform(async signal=>{
      let revision=draftId,records=drawings;
      if(!revision){
        const created=await workflow(signal).createDraft({projectId,status:'active',activeRevisionId:revisionId,rowVersion:draftList.projectRowVersion});
        revision=created.revisionId;setDraftId(revision);
        setDraftList(current=>({...current,drafts:[created]}));
        records=await readDrawings(revision,signal);setDrawings(records);
      }
      const target=records.find(item=>item.screenId===drawing.screenId);
      if(!target||!semanticEqual(target.scene,drawing.scene)||records.some(item=>item.equipmentIds.includes(device.equipmentId))){
        setBlocked(true);throw Error('设备或位置图已变化，请重新读取后定位。');
      }
      const candidate=placeAuxiliaryEquipment(target.scene,device,point),client=locationClient(revision);
      let result;
      try{result=await client.save(candidate,target.rowVersion,target.revisionRowVersion,signal);}
      catch(failure){
        if(signal.aborted)throw failure;
        if(failure.status===409)setBlocked(true);
        if(![0,408,502,503,504].includes(failure.status))throw failure;
        try {
          result=await client.get(candidate.screenId,false,signal);
          if(result.rowVersion!==(BigInt(target.rowVersion)+1n).toString()
            ||result.revisionRowVersion!==(BigInt(target.revisionRowVersion)+1n).toString()
            ||!semanticEqual(result.scene,candidate))throw failure;
        } catch {
          setBlocked(true);throw Error('保存结果待核验，请重新读取位置图。');
        }
      }
      signal.throwIfAborted();
      setDrawings(records.map(item=>({...item,revisionRowVersion:result.revisionRowVersion,
        ...(item.screenId===target.screenId?{rowVersion:result.rowVersion,scene:result.scene,equipmentIds:[...item.equipmentIds,device.equipmentId]}:{})})));
      setPoint(null);
      onLocated(device,target.screenId,result.scene.elements.find(item=>item.equipmentId===device.equipmentId),revision);
    });
  }
  return <Dialog title={`定位设备 · ${name}`} className="aux-quick-placement" wide busy={busy} onClose={onClose}
    footer={<><button type="button" className="eg-button" disabled={busy} onClick={onClose}>关闭</button>
      {error&&<button type="button" className="eg-button" disabled={busy} onClick={reload}>重新读取</button>}
      <button type="button" className="eg-button eg-button-primary" disabled={busy||blocked||!point||!drawing} onClick={confirm}>确定位置</button></>}>
    <p role="status">{busy?'正在读取或保存位置…':`还有 ${remaining} 台待定位 · 确定后保存到工程草稿`}</p>
    {error&&<p role="alert">{error}</p>}
    {!!draftList&&(draftList.drafts.length>1||draftList.nextBeforeRevisionNumber)&&<label>编辑版本
      <select value={draftId} disabled={busy||!!preferredDraftId&&draftId===preferredDraftId} onChange={event=>selectDraft(event.target.value)}>
        <option value="">请选择编辑版本</option>
        {draftList.drafts.map(draft=><option key={draft.revisionId} value={draft.revisionId}>版本 {draft.revisionNumber} · {draft.changeNote}</option>)}
      </select>
    </label>}
    {drawing&&<><label>楼层<select value={drawing.screenId} disabled={busy} onChange={event=>{setSelected(event.target.value);setPoint(null);}}>
      {choices.map(item=><option key={item.screenId} value={item.screenId}>{item.name}</option>)}
    </select></label>
      <div className="aux-quick-placement-plan" style={{aspectRatio:`${scene.width} / ${height}`}}>
        <SceneSvg scene={scene} hideNavigation cadOutlineOnly={isPdfOutlineBackground(scene.cadBackground)} onCanvasPointer={pickPoint}/>
        {point&&<span aria-hidden="true" style={{left:`${(point.x+11)/scene.width*100}%`,top:`${(point.y+11)/height*100}%`}}/>}
      </div></>}
    {!busy&&!drawing&&!!draftList&&(!draftList.drafts.length||draftId)&&!error&&<p>该站点暂无可定位的楼层图。</p>}
  </Dialog>;
}
