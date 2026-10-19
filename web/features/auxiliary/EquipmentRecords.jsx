import React,{useEffect,useId,useMemo,useRef,useState} from 'react';
import {EquipmentEvents} from './EquipmentEvents.jsx';
import {EquipmentTrends} from './EquipmentTrends.jsx';
import {EquipmentEventComparison} from './EquipmentEventComparison.jsx';
import {equipmentEventChoices} from './equipment-events.mjs';
import {equipmentTrendChoices} from './equipment-trends.mjs';

export function EquipmentRecords(props){
  const hasTrends=useMemo(()=>equipmentTrendChoices(props.device).length>0,[props.device]),hasComparison=useMemo(()=>equipmentEventChoices(props.device).length>1,[props.device]);
  const [selected,setSelected]=useState(hasTrends?'trends':'events'),[eventReference,setEventReference]=useState(null),id=useId(),eventsTab=useRef(null);
  useEffect(()=>{if(eventReference)eventsTab.current?.focus();},[eventReference]);
  const tabs=[...(hasTrends?[['trends','专业量测趋势']]:[]),['events','原始 SOE'],...(hasComparison?[['comparison','多信号 SOE 对照']]:[])],mode=tabs.some(([name])=>name===selected)?selected:tabs[0][0];
  function navigate(event){
    if(!['ArrowLeft','ArrowRight','Home','End'].includes(event.key))return;event.preventDefault();event.stopPropagation();
    const index=tabs.findIndex(([name])=>name===mode),next=event.key==='Home'?0:event.key==='End'?tabs.length-1:(index+(event.key==='ArrowRight'?1:tabs.length-1))%tabs.length;
    setSelected(tabs[next][0]);event.currentTarget.parentElement.querySelectorAll('[role=tab]')[next]?.focus();
  }
  function inspectRole(reference){setEventReference(reference);setSelected('events');}
  return <section className="aux-equipment-records" aria-label="设备历史记录"><div role="tablist" aria-label="设备记录类型">{tabs.map(([name,label])=><button type="button" className="button" role="tab" key={name} ref={name==='events'?eventsTab:null} id={`${id}-${name}`} aria-selected={mode===name} aria-controls={`${id}-panel`} tabIndex={mode===name?0:-1} onKeyDown={navigate} onClick={()=>setSelected(name)}>{label}</button>)}</div>
    <div role="tabpanel" id={`${id}-panel`} aria-labelledby={`${id}-${mode}`}>{mode==='trends'?<EquipmentTrends {...props}/>:mode==='comparison'?<EquipmentEventComparison {...props} onInspectRole={inspectRole}/>:<EquipmentEvents {...props} initialReference={eventReference}/>}</div>
  </section>;
}
