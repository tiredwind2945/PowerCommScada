import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createControlClient} from '../../control/client.mjs';
import {publishedLightingScenes,lightingBatchScenes} from '../../control/intent.mjs';
import {sceneExecutable} from '../../control/scene-run.mjs';
import {subscribeAuthorityInvalidation} from '../../../shared/lifecycle/authority-events.mjs';

// Reuse v2's scene row and batch controls with the published control service.
// Selecting a scene opens the official review flow; this component never writes.
export function LightingSceneControls({context,equipmentIds,preview=false,onOpenScene,onConfigure}){
 const [page,setPage]=useState(null),[message,setMessage]=useState('正在读取已发布照明场景…'),[refresh,setRefresh]=useState(0);
 const serial=useRef(0),callbacks=useRef({context,onOpenScene});callbacks.current={context,onOpenScene};
 const scopeKey=JSON.stringify([context.projectId,context.revisionId,context.actorUserId,equipmentIds]);
 const client=useMemo(()=>createControlClient(context),[context.projectId,context.csrfToken]);
 useEffect(()=>subscribeAuthorityInvalidation(()=>{serial.current++;setPage(null);setMessage('授权范围已变化，请刷新照明场景。');}),[]);
 useEffect(()=>{
  const n=++serial.current,abort=new AbortController();setPage(null);
  if(preview||!context.visible){setMessage(preview?'草稿预览不读取或执行运行场景。':'');return()=>abort.abort();}
  setMessage('正在读取已发布照明场景…');
  void client.published(abort.signal).then(body=>{
   if(n!==serial.current)return;
   if(body.targetSet.revisionId!==context.revisionId)throw new Error('场景目录与当前画面修订不一致，请刷新工程。');
   setPage(body);setMessage(body.enabled?'先核对已发布场景的设备范围与动作，再申请执行。':'控制能力未开启，可核对已发布场景。');
  }).catch(error=>{if(n!==serial.current)return;setPage(null);setMessage(error.message||'照明场景读取失败，请刷新。');if(error.status===401)callbacks.current.context.onSessionExpired?.();});
  return()=>{serial.current++;abort.abort();};
 },[client,scopeKey,context.visible,context.refreshVersion,preview,refresh]);
 const scenes=publishedLightingScenes(page,equipmentIds),onScenes=lightingBatchScenes(page,equipmentIds,'close'),offScenes=lightingBatchScenes(page,equipmentIds,'open');
 function open(scene){if(!page||preview||!context.visible||!scenes.includes(scene))return;callbacks.current.onOpenScene?.({projectId:context.projectId,revisionId:page.targetSet.revisionId,sceneId:scene.sceneId,equipmentIds:[...equipmentIds]});}
 return <div className="v2-published-lighting">
  <div className="v2-light-scene-row" role="group" aria-label="已发布照明场景"><span>场景</span>{scenes.slice(0,2).map(scene=><button type="button" className="v2-light-scene-button" key={scene.sceneId} disabled={preview} onClick={()=>open(scene)} title={scene.enabled?'核对已发布场景':'此场景已停用，仅供核对'}>{scene.name}</button>)}{scenes.length>2&&<details><summary className="link-button">更多场景</summary>{scenes.slice(2).map(scene=><button type="button" className="v2-light-scene-button" key={scene.sceneId} onClick={()=>open(scene)}>{scene.name}</button>)}</details>}{onConfigure&&<button type="button" className="link-button" onClick={onConfigure}>配置场景</button>}</div>
  <div className="v2-control-result"><div className="v2-lighting-aux" aria-label="辅助批量照明操作">{[['全部开灯',onScenes],['全部关灯',offScenes]].map(([label,choices])=><button type="button" className="v2-control-button" key={label} disabled={choices.length!==1||!sceneExecutable(page,choices[0])||preview} title={choices.length===1?'核对匹配当前照明目录的已发布场景':choices.length?'存在多个匹配场景，请明确选择':'尚无完整覆盖当前照明目录的已发布场景'} onClick={()=>open(choices[0])}>{label}</button>)}</div><button type="button" className="link-button" disabled={preview} onClick={()=>setRefresh(value=>value+1)}>刷新场景</button></div>
  <p className="v2-published-scene-status" role="status">{message}{page&&!scenes.length?' 当前尚无已发布照明场景。':''}</p>
 </div>;
}
