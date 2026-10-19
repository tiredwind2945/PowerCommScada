import React,{useEffect,useRef,useState} from 'react';
import {createEquipmentClient} from '../equipment/client.mjs';
export function ControlDevicePicker({context,revisionRowVersion,selected,onSelect,editable}){
 const [directory,setDirectory]=useState(null),[message,setMessage]=useState(''),[busy,setBusy]=useState(false);
 const sequence=useRef(0),abort=useRef(null);
 useEffect(()=>{sequence.current++;abort.current?.abort();setDirectory(null);setBusy(false);return()=>{sequence.current++;abort.current?.abort();};},[context.projectId,context.revisionId,revisionRowVersion,context.visible]);
 async function load(){const n=++sequence.current;abort.current?.abort();abort.current=new AbortController();setBusy(true);setDirectory(null);
  try{const body=await createEquipmentClient(context).draft(abort.current.signal);if(n!==sequence.current)return;if(body.revisionRowVersion!==revisionRowVersion)throw new Error('工程版本已变化，请重新读取控制草稿。');setDirectory(body.directory);setMessage('从同版本设备目录选择点位后，核对负责节点与模拟来源绑定。');}
  catch(e){if(n===sequence.current){setMessage(e.message);if(e.status===401)context.onSessionExpired?.();}}finally{if(n===sequence.current)setBusy(false);}
 }
 const equipment=directory?.equipment.find(e=>e.equipmentId===selected.equipmentId);
 return <div className="pc-control-state"><h4>指定可控设备</h4><button type="button" disabled={!editable||busy} onClick={()=>void load()}>读取设备目录</button><p role="status">{message}</p>{directory&&<div className="pc-control-fields"><label>选择设备<select value={equipment?.equipmentId||''} disabled={!editable} onChange={e=>onSelect({equipmentId:e.target.value,pointId:'',nodeId:'',targetBindingId:'',protocolControl:undefined,permissives:[],feedback:undefined,enabled:false})}><option value="">请选择设备</option>{directory.equipment.map(e=><option key={e.equipmentId} value={e.equipmentId}>{e.name} · {e.equipmentId}</option>)}</select></label>{equipment&&<label>设备关联点<select value={selected.pointId} disabled={!editable} onChange={e=>onSelect({pointId:e.target.value,nodeId:'',targetBindingId:'',protocolControl:undefined,enabled:false})}><option value="">请选择关联点</option>{equipment.pointBindings.map(b=><option key={b.slotId} value={b.pointId}>{equipment.slots.find(s=>s.slotId===b.slotId)?.name||b.slotId} · {b.pointId}</option>)}</select></label>}</div>}</div>;
}
