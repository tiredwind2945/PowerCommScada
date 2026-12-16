import React from 'react';
import {Dialog,Field} from '../../shared/ui/engineering-ui.jsx';
import './iec104-channel-mode.css';

export const iec104ModeLabels={selectBeforeExecute:'预置后执行',direct:'直接执行'};
export function Iec104ModeStatus({label,value,pending,onEdit,disabled}){
  return <div className="icm-status">
    <span className="ps-tag"><span>{label}：</span>{value}{pending?' · 待保存':''}</span>
    {onEdit&&<button type="button" className="eg-button" disabled={disabled} onClick={onEdit}>设置方式</button>}
  </div>;
}

export function Iec104ModeImpact({rows,empty,showMode=false}){
  return <section className="icm-impact" aria-label="受影响点位">
    <strong>{rows.length?'受影响点位（'+rows.length+'）':'现有点位不变'}</strong>
    {rows.length?<div className="icm-impact-scroll"><table className={showMode?'icm-impact-with-mode':undefined}>
      <thead><tr><th scope="col">点位</th><th scope="col">动作</th><th scope="col">命令点号</th>{showMode&&<th scope="col">改为</th>}</tr></thead>
      <tbody>{rows.map(row=><tr key={row.key}><td>{row.name}{row.readOnly&&<small>仅查看</small>}</td>
        <td>{row.action}</td><td>{row.address}</td>{showMode&&<td>{row.mode}</td>}</tr>)}</tbody>
    </table></div>:empty&&<p>{empty}</p>}
  </section>;
}

export function Iec104ModeDialog({title,label,mode,onChange,onClose,onApply,disabled,rows,warning,confirmed,onConfirm,
  applyLabel='应用到编辑',confirmLabel='已核对设备要求和受影响点位',busy=false,checking=false,error=''}){
  return <Dialog title={title} className="icm-dialog" busy={busy} onClose={onClose}
    footer={<><button type="button" className="eg-button" disabled={busy} onClick={onClose}>取消</button>
      <button type="button" className="eg-button primary" disabled={disabled||checking||busy||!!error} onClick={onApply}>{applyLabel}</button></>}>
    <div className="icm-dialog-content">
      <Field standard label={label}><select aria-label={label} value={mode} disabled={busy||checking} onChange={e=>onChange(e.target.value)}>
        {Object.entries(iec104ModeLabels).map(([value,name])=><option key={value} value={value}>{name}</option>)}
      </select></Field>
      {error?<p className="eg-inline-alert" role="alert">{error}</p>:checking?<p role="status">正在核对通道和受影响点位…</p>:
        <Iec104ModeImpact rows={rows} empty="新点继承所选方式。"/>}
      {warning&&<p className="icm-notice">{warning}</p>}
      {onConfirm&&<label className="icm-check"><input type="checkbox" checked={confirmed} disabled={busy||checking||!!error} onChange={e=>onConfirm(e.target.checked)}/>
        <span>{confirmLabel}</span></label>}
    </div>
  </Dialog>;
}
