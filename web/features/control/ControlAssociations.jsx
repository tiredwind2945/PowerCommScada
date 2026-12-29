import React,{useEffect,useRef,useState} from 'react';
import {createControlClient} from './client.mjs';
import {actionLabels} from './model.mjs';
import {createEquipmentClient} from '../equipment/client.mjs';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
import './control-associations.css';

function pointName(device,target){
 const slot=device?.pointBindings.find(b=>b.pointId===target.pointId)?.slotId;
 return device?.slots.find(s=>s.slotId===slot)?.name||'待核对来源';
}

export function ControlAssociations({context,device,revisionVersion,lighting=false}){
 const [data,setData]=useState(null),[error,setError]=useState(''),[refresh,setRefresh]=useState(0);
 const [cursor,setCursor]=useState(null);
 const latest=useRef(context);latest.current=context;
 const equipmentId=device?.equipmentId||'';
 const scope=JSON.stringify([context.projectId,context.revisionId,context.actorUserId,context.readOnly,
  context.epoch,context.refreshVersion,equipmentId,revisionVersion,refresh]);
 useEffect(()=>{
  const abort=new AbortController(),{signal}=abort;
  const unsubscribe=subscribeAuthorityInvalidation(()=>{
   abort.abort();setData(null);setError('权限已变化，请重新读取。');
  });
  setData(null);setError('');
  const ctx=latest.current;
  const page=createControlClient(ctx).targetPage({equipmentId,published:!!ctx.readOnly,
   ...(cursor?.scope===scope?cursor.params:{})},signal);
  const directory=equipmentId?null:createEquipmentClient(ctx).draft(signal);
  Promise.all([page,directory]).then(([result,catalog])=>{
   if(signal.aborted)return;
   if((revisionVersion||catalog?.revisionRowVersion)!==result.revisionRowVersion)
    throw Error('设备与操作配置版本不一致，请刷新设备目录。');
   setData({scope,page:result,directory:catalog?.directory});
  }).catch(reason=>{
   if(signal.aborted)return;
   if(reason.status===401)latest.current.onSessionExpired?.();
   if(reason.status!==403||!equipmentId)setError(reason.message||'无法读取控制关联。');
  });
  return()=>{abort.abort();unsubscribe();};
 },[scope,cursor]);
 const reload=()=>setRefresh(value=>value+1);
 if(error)return <p role="status" className="pc-association-status">{error} <button className="pc-control" onClick={reload}>重新读取</button></p>;
 if(data?.scope!==scope)return null;
 const {page,directory}=data;
 if(equipmentId&&!page.targets.length)return null;
 const devices=new Map((device?[device]:directory.equipment).map(d=>[d.equipmentId,d]));
 const rows=page.targets.filter(t=>!lighting||devices.get(t.equipmentId)?.cardTemplate?.templateId==='light')
  .sort((a,b)=>(a.operation?.name||a.targetId).localeCompare(b.operation?.name||b.targetId,'zh-CN',{numeric:true}));
 return <section className={device?'ae-form-section pc-associations':'pc-associations pc-associations-page'}>
  <div className={device?'ae-section-heading':'pc-module-header'}>
   <h3>{lighting?'照明回路操作':'遥控与遥调'} <small>{rows.length} 个动作</small></h3>
   {!device&&<button className="pc-control" onClick={reload}>刷新</button>}
  </div>
  <p>关联采集点用于核对设备和动作。启用前需确认命令地址、编码、来源代次及独立反馈。</p>
  <div className="pc-association-table"><table>
   <thead><tr>{!device&&<th>设备</th>}<th>点表与动作</th><th>关联采集点</th><th>命令 IOA</th><th>状态</th></tr></thead>
   <tbody>{rows.map(t=>{
    const d=devices.get(t.equipmentId);
    return <tr key={t.targetId}>{!device&&<td>{d?.name||t.equipmentId}</td>}
     <td>{t.operation?.name||actionLabels[t.action]}</td><td>{pointName(d,t)}</td>
     <td>{t.protocolControl?.ioa??'待核对'}</td><td>{t.enabled?'已启用':'未启用'}</td></tr>;
   })}</tbody>
  </table></div>
  {!rows.length&&<p>本页暂无匹配的设备操作。</p>}
  {(page.nextAfter||cursor?.scope===scope)&&<div className="pc-association-pages">
   <button className="pc-control" disabled={cursor?.scope!==scope} onClick={()=>setCursor(null)}>首页</button>
   <button className="pc-control" disabled={!page.nextAfter} onClick={()=>setCursor({scope,params:{afterTargetId:page.nextAfter,expectedRowVersion:page.rowVersion}})}>下一页</button>
  </div>}
 </section>;
}
