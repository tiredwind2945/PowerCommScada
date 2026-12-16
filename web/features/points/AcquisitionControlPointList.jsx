import React from 'react';
import {Badge,Icon} from '../../shared/ui/engineering-ui.jsx';
import {usePointSequenceColumn} from '../../shared/ui/PointNameResizeHandle.jsx';
import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import {Iec104ModeStatus} from './Iec104ChannelMode.jsx';
import {PointMaintenanceToolbar} from './PointMaintenanceLayout.jsx';

export function AcquisitionControlPointList({tabs,typePanel,kind,search,onSearchChange,onSearch,locked,
  modeStatus,onAdd,onPaste,addDisabled,pasteDisabled,rows,showActions,pagination,empty,notice,footnote,children}){
  const sequence=usePointSequenceColumn(),analog=kind==='setpoint';
  const label=analog?'遥调点':'遥控点';
  return <div className="eg-device-points eg-config-data">
    <section className="eg-list-pane ps-point-list" aria-label="采集点列表">
      <div className="eg-pane-heading">{tabs}
        <PointMaintenanceToolbar leading={modeStatus&&<Iec104ModeStatus {...modeStatus}/>} search={search} onSearchChange={onSearchChange} onSearch={onSearch}
          searchLabel="按设备名、点名或命令点号搜索" placeholder="搜索设备名、点名或命令点号" locked={locked}>
          {onAdd&&<button className="eg-button primary" type="button" disabled={locked||addDisabled} onClick={onAdd}><Icon name="plus"/>添加{label}</button>}
          {onPaste&&<button className="eg-button" type="button" disabled={locked||pasteDisabled} onClick={onPaste}>粘贴新增</button>}
        </PointMaintenanceToolbar>
      </div>
      {notice}
      {rows.length?<div {...typePanel} className="eg-table-wrap ps-point-table-wrap">
        <table className="eg-data-table ps-point-table">
          <colgroup>{sequence.col}<col/><col className="ps-col-type"/><col className="ps-col-address"/><col/>
            {analog&&<><col/><col/></>}<col className="ps-col-value"/>{showActions&&<col className="ps-col-actions"/>}</colgroup>
          <thead><tr>{sequence.heading}{['设备 / 点位','动作','命令地址','执行方式',...(analog?['量程 / 单位','反馈']:[]),
            '状态',...(showActions?['操作']:[])].map(heading=><th key={heading} scope="col">{heading}</th>)}</tr></thead>
          <tbody>{rows.map(row=><tr key={row.id} className={row.selected?'selected':undefined}>
            <td className="ps-point-row-index">{row.sequence}</td>
            <td title={row.identity}>
              {row.onEdit?<button className="ps-point-name" type="button" disabled={row.editDisabled} onClick={row.onEdit}>{row.name}</button>:
                <span className="ps-point-text">{row.name}</span>}
              {row.device&&<small>{row.device}</small>}
            </td>
            <td>{row.action}</td><td className="ps-point-address" title={row.addressTitle}>{row.address}</td>
            <td>{row.mode}</td>
            {analog&&<><td title={row.range}>{row.range||'—'}</td><td title={row.feedbackId}>{row.feedback||'—'}</td></>}
            <td><Badge tone={row.statusTone||'neutral'}>{row.status}</Badge></td>
            {showActions&&<td><div className="ps-point-row-actions">
              {row.actionNote&&<span title={row.actionNoteTitle}>{row.actionNote}</span>}
              {row.onEdit&&<button type="button" className="ps-point-action" disabled={row.editDisabled} onClick={row.onEdit}>编辑</button>}
              {row.onInsert&&<button type="button" className="ps-point-action" disabled={row.insertDisabled}
                aria-label={`参考 ${row.name} 插入${label}`} title="在此行后插入" onClick={row.onInsert}>插入</button>}
              {row.onPasteInsert&&<button type="button" className="ps-point-action" disabled={row.insertDisabled}
                aria-label={`参考 ${row.name} 粘贴插入${label}`} onClick={row.onPasteInsert}>粘贴插入</button>}
              {row.onRemove&&<button type="button" className="ps-point-action" disabled={row.editDisabled} onClick={row.onRemove}>删除</button>}
            </div></td>}
          </tr>)}</tbody>
        </table>
      </div>:<div {...typePanel} className="eg-empty">
        <strong>{empty.title}</strong>{empty.detail&&<p>{empty.detail}</p>}
        {empty.onRetry&&<button className="eg-button" type="button" onClick={empty.onRetry}>重试</button>}
      </div>}
      {pagination&&<TablePagination {...pagination}/>}
      {footnote&&<div className="eg-pane-footnote">{footnote}</div>}
    </section>
    {children}
  </div>;
}
