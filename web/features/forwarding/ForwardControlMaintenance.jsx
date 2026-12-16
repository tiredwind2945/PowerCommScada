import React from 'react';
import {Iec104ModeStatus} from '../points/Iec104ChannelMode.jsx';
import {PointMaintenanceToolbar} from '../points/PointMaintenanceLayout.jsx';
import {usePointSequenceColumn} from '../../shared/ui/PointNameResizeHandle.jsx';
import {Badge,EmptyState} from '../../shared/ui/engineering-ui.jsx';
import './local-control-routes.css';

export function ForwardControlToolbar({search,onSearchChange,onSearch,leading,modeStatus,locked,children}){
  return <PointMaintenanceToolbar compact search={search} onSearchChange={onSearchChange}
    onSearch={onSearch} locked={locked} leading={(leading||modeStatus)&&<>{leading}{modeStatus&&<Iec104ModeStatus {...modeStatus}/>}</>}
    searchLabel="搜索转发控制点" placeholder="搜索点名或点号"><div className="icm-action-group">{children}</div></PointMaintenanceToolbar>;
}

export function ForwardControlTable({rows,empty='暂无转发控制点',editable=false,offset=0,onEdit,onInsert,onBatchInsert,onRemove}){
  const sequence=usePointSequenceColumn();
  if(!rows.length)return <EmptyState title={empty}/>;
  return <div className="eg-table-wrap ps-point-table-wrap fcr-table-wrap">
    <table className="eg-data-table ps-point-table fcr-table">
      <colgroup>{sequence.col}<col/><col className="ps-col-type"/><col className="fcr-col-command"/><col className="fcr-col-mode"/><col className="ps-col-value"/>{editable&&<col className="ps-col-actions"/>}</colgroup>
      <thead><tr>{sequence.heading}<th scope="col">下游控制点</th><th scope="col">动作</th>
        <th scope="col">上级公共地址 / 命令点号</th><th scope="col">上级下令方式</th><th scope="col">配置状态</th>{editable&&<th scope="col">操作</th>}</tr></thead>
      <tbody>{rows.map((row,index)=><tr key={row.key} className={row.selected?'selected':undefined}>
        <td className="ps-point-row-index">{offset+index+1}</td>
        <td title={row.identifier}>{row.name}{row.unit&&<small> · {row.unit}</small>}</td>
        <td>{row.action}</td><td className="fcr-numeric">{row.address}</td>
        <td>{row.mode||'—'}</td><td title={row.detail}><Badge tone={row.tone||'neutral'}>{row.status}</Badge></td>
        {editable&&<td><div className="ps-point-row-actions">
          <button type="button" className="ps-point-action" disabled={!onEdit} onClick={()=>onEdit?.(index)}>编辑</button>
          <button type="button" className="ps-point-action" disabled={!onInsert} onClick={()=>onInsert?.(index)}>插入</button>
          <button type="button" className="ps-point-action" disabled={!onBatchInsert} onClick={()=>onBatchInsert?.(index)}>批量插入</button>
          <button type="button" className="ps-point-action" disabled={!onRemove} onClick={()=>onRemove?.(index)}>移除</button>
        </div></td>}
      </tr>)}</tbody>
    </table>
  </div>;
}
