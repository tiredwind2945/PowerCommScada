import {ForwardControlTable,ForwardControlToolbar} from './ForwardControlMaintenance.jsx';
import {usePointSequenceColumn} from '../../shared/ui/PointNameResizeHandle.jsx';
import {forwardCounterTab,forwardMaintenanceKind,supportsCounterForwarding} from './forward-point-tabs.mjs';
import React,{useEffect,useId,useMemo,useRef,useState} from 'react';
import {createDataClient} from '../data/client.mjs';
import {maintenancePointKind,maintenancePointTypeLabel} from '../points/point-entry.mjs';
import {PointMaintenanceToolbar} from '../points/PointMaintenanceLayout.jsx';
import {PointTypeTabs,fourRemotePointTabs} from '../../shared/ui/PointTypeTabs.jsx';
import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import {Badge} from '../../shared/ui/engineering-ui.jsx';

const actionLabel={open:'分闸',close:'合闸',setpoint:'遥调'};
const match=(items,needle)=>!needle||items.some(item=>String(item??'').toLowerCase().includes(needle));
const address=m=>m.iec104Address?`${m.iec104Address.ioa} · TI ${m.iec104Address.typeId}`:
  m.udpAddress?[m.udpAddress.monitorIndex,m.udpAddress.key].filter(x=>x!==undefined).join(' · '):
  `${m.modbusAddress.table} · ${m.modbusAddress.offset}`;
const outputNumber=m=>m.iec104Address?.ioa??m.udpAddress?.monitorIndex??m.modbusAddress?.offset??0;
const compare=(a,b)=>a.outputNumber-b.outputNumber||(a.id<b.id?-1:a.id>b.id?1:0);

export function PublishedForwardPointSelection({selected,configuration,revisionId,kind,onKindChange,onSessionExpired}){
  const sequenceColumn=usePointSequenceColumn();
  const id=useId(),abortCallback=useRef(onSessionExpired);abortCallback.current=onSessionExpired;
  const [query,setQuery]=useState(''),[search,setSearch]=useState(''),[number,setNumber]=useState(1),[size,setSize]=useState(20);
  const [metadata,setMetadata]=useState(null);
  const command=kind==='control'||kind==='setpoint';
  const {projectId}=configuration;
  const rows=useMemo(()=>{
    const destinationId=selected.destinationId;
    if(command){
      const points=new Map((configuration.controlPoints||[]).map(p=>[p.targetId,p]));
      return (configuration.controlMappings||[]).filter(m=>m.destinationId===destinationId&&(m.action==='setpoint')===(kind==='setpoint'))
        .map(m=>({id:JSON.stringify([m.ioa,m.action,m.targetId]),pointId:points.get(m.targetId)?.pointId,
          outputNumber:m.ioa,output:`${selected.iec104Server?.commonAddress??'—'} / ${m.ioa}`,type:actionLabel[m.action]}))
        .sort(compare);
    }
    return configuration.mappings.filter(m=>m.destinationId===destinationId&&forwardMaintenanceKind(m.expectedPointType,maintenancePointKind(m.expectedPointType))===kind)
      .map(m=>({id:m.mappingId,pointId:m.sourcePointId,outputNumber:outputNumber(m),output:address(m),
        enabled:m.enabled,type:maintenancePointTypeLabel(m.expectedPointType)})).sort(compare);
  },[selected,configuration,kind,command]);
  const ranges=useMemo(()=>configuration.iec104Ranges.filter(r=>r.destinationId===selected.destinationId
    &&(kind==='signal'?[1,30].includes(r.sourceTypeId):kind==='measurement'&&[13,36].includes(r.sourceTypeId))),
    [configuration,selected.destinationId,kind]);
  const visible=useMemo(()=>rows.filter(row=>match([row.pointId,row.output,row.type],search)),[rows,search]);
  const pages=Math.max(1,Math.ceil(visible.length/size)),current=Math.min(number,pages),offset=(current-1)*size;
  const slice=useMemo(()=>visible.slice(offset,offset+size),[visible,offset,size]);
  const ids=useMemo(()=>[...new Set(slice.map(row=>row.pointId).filter(Boolean))],[slice]);
  useEffect(()=>{
    if(!ids.length)return;
    const abort=new AbortController(), data=createDataClient({projectId,purpose:'realtime'});
    let cursor=0,failed=false,expired=false;
    const names=new Map();
    (async()=>{
      await Promise.all(Array.from({length:Math.min(ids.length,4)},async()=>{
        while(cursor<ids.length&&!abort.signal.aborted&&!expired){
          const pointId=ids[cursor++];
          try{
            const result=await data.points({projectId,expectedActiveRevisionId:revisionId,exactPointId:pointId,limit:1},abort.signal);
            const point=result.points[0];
            if(point?.metadataRevisionId===revisionId&&!point.metadataUnavailable)names.set(pointId,point.name);
          }catch(error){
            if(abort.signal.aborted)return;
            failed=true;
            if(error.status===401&&!expired){expired=true;abortCallback.current?.();}
          }
        }
      }));
      if(!abort.signal.aborted)setMetadata({ids,names,failed});
    })();
    return()=>abort.abort();
  },[ids,projectId,revisionId]);
  const currentNames=metadata?.ids===ids?metadata:null;
  const rangeRows=ranges.filter(r=>match([r.sourceChannelId,r.firstInputIoa,r.lastInputIoa,r.firstOutputIoa],search));
  const changeKind=next=>{onKindChange(next);setQuery('');setSearch('');setNumber(1);};
  return <section className="fps-page" aria-label="已发布转发点维护">
    <div className="eg-list-pane ps-point-list fps-maintenance">
      <div className="eg-pane-heading"><PointTypeTabs types={[...fourRemotePointTabs,forwardCounterTab]} value={kind} id={id} label="转发点类型" onChange={changeKind}/>
        {command?<ForwardControlToolbar modeStatus={selected.protocol==='iec104Server'?{label:'主站下令',value:'仅配置工程映射'}:undefined} search={query} onSearchChange={setQuery} onSearch={()=>{setSearch(query.trim().toLowerCase());setNumber(1);}}/>:<PointMaintenanceToolbar search={query} onSearchChange={setQuery} placeholder="搜索输出地址或源点 ID"
          searchLabel="搜索输出地址或源点 ID" onSearch={()=>{setSearch(query.trim().toLowerCase());setNumber(1);}}/>}
      </div>
      <div id={`${id}-panel`} role="tabpanel" aria-labelledby={`${id}-${kind}`} tabIndex={0} className="eg-table-wrap ps-point-table-wrap">
        {command?<ForwardControlTable rows={slice.map(row=>({key:row.id,
          name:currentNames?.names.get(row.pointId)||row.pointId||'—',identifier:row.pointId,action:row.type,address:row.output,status:'工程映射'
        }))} offset={offset} empty={selected.protocol!=='iec104Server'?'此目标不支持该类型':search?'没有匹配的控制点':'暂无转发控制点'}/>:slice.length?<table className="eg-data-table ps-point-table">
          <colgroup>{sequenceColumn.col}<col/><col className="ps-col-type"/><col style={{width:180}}/><col className="ps-col-value"/></colgroup>
          <thead><tr>{sequenceColumn.heading}<th scope="col">采集点名称</th><th scope="col">点类型</th>
            <th scope="col">输出地址</th><th scope="col">配置状态</th></tr></thead>
          <tbody>{slice.map((row,index)=><tr key={row.id}>
            <td className="ps-point-row-index">{offset+index+1}</td>
            <td title={row.pointId}>{currentNames?.names.get(row.pointId)||row.pointId||'—'}</td><td>{row.type}</td><td>{row.output}</td>
            <td><Badge tone={row.enabled?'blue':'neutral'}>{row.enabled?'配置启用':'配置停用'}</Badge></td>
          </tr>)}</tbody>
        </table>:<div className="eg-empty"><strong>{(command&&selected.protocol!=='iec104Server'||kind==='other'&&!supportsCounterForwarding(selected))?'此目标不支持该类型':search?'没有匹配的逐点映射':'暂无逐点映射'}</strong>
          {ranges.length>0&&<p>此目标另有按地址区间转发的配置，见下方。</p>}</div>}
        {!!rangeRows.length&&<details className="fps-card"><summary>按地址区间转发（{rangeRows.length} 条规则）</summary>
          <table className="eg-data-table ps-point-table"><thead><tr><th scope="col">采集通道</th><th scope="col">采集地址区间</th>
            <th scope="col">输出地址区间</th><th scope="col">配置状态</th></tr></thead>
            <tbody>{rangeRows.map(r=><tr key={r.rangeId}><td>{r.sourceChannelId}</td><td>{r.firstInputIoa}–{r.lastInputIoa} · TI {r.sourceTypeId}</td>
              <td>{r.firstOutputIoa}–{r.firstOutputIoa+r.lastInputIoa-r.firstInputIoa} · TI {r.outputTypeId}</td><td>{r.enabled?'配置启用':'配置停用'}</td></tr>)}</tbody>
          </table>
        </details>}
      </div>
      {currentNames?.failed&&<p className="eg-note" role="status">部分点名未能读取，仍可按源点 ID 核对。</p>}
      <TablePagination pageNumber={current} pageSize={size} totalPages={pages} totalCount={visible.length}
        onPage={page=>setNumber(page==='last'?pages:page)} onPageSize={value=>{setSize(value);setNumber(1);}}/>
    </div>
  </section>;
}
