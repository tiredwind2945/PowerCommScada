import React, {useId, useState} from 'react';
import {CaretDown} from '@phosphor-icons/react/CaretDown';
import {EmptyRows, Message} from './components.jsx';
import './log-workspace.css';

function LogRow({record}) {
  const [expanded, setExpanded] = useState(false);
  const detailId = useId();
  return <>
    <tr className="pc-log-row" data-expanded={expanded || undefined}>
      <td className="pc-log-time">{record.time || '—'}</td>
      <td>{record.level ? <span className="pc-log-level" data-level={record.levelCode}>{record.level}</span> : '—'}</td>
      <td className="pc-log-source">{record.source || '—'}</td>
      <td>{record.content}</td>
      <td>{record.details && <button type="button" className="pc-log-toggle" aria-expanded={expanded} aria-controls={detailId}
        onClick={() => setExpanded(value => !value)}>{expanded ? '收起详情' : '查看详情'}<CaretDown size={12} aria-hidden="true"/></button>}</td>
    </tr>
    {record.details && <tr id={detailId} className="pc-log-detail" hidden={!expanded}>
      <td colSpan={5}>{record.details}</td>
    </tr>}
  </>;
}

// Both log sources supply presentation records; this page has no storage or business branch.
export function LogWorkspace({toolbar, notice, message, error, beforeTable, records, busy, loaded, footer}) {
  return <section className="pc-iam-audit-panel pc-log-workspace pc-module-page" aria-label="日志与事件">
    <header className="pc-log-toolbar pc-module-header pc-module-header--sticky">{toolbar}</header>
    <div className="pc-module-body pc-module-body--inset">
    {notice&&<p className="pc-iam-muted pc-log-source-notice" role="status">{notice}</p>}
    {message&&<Message error={error}>{message}</Message>}
    {beforeTable}
    <div className="pc-iam-table-wrap pc-log-records" role="region" aria-label="日志记录，可横向滚动" tabIndex={0}><table>
      <caption className="pc-iam-sr-only">日志与事件记录</caption>
      <thead><tr>{['时间（北京）','等级','来源 / 动作','摘要','详情'].map(label=><th key={label} scope="col">{label}</th>)}</tr></thead>
      <tbody>{records.map(record => <LogRow key={record.id} record={record}/>)}
        {!records.length&&<EmptyRows columns={5} busy={busy} loaded={loaded}/>}
      </tbody>
    </table></div>
    {footer&&<div className="pc-log-footer">{footer}</div>}
    </div>
  </section>;
}
