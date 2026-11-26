import React from 'react';
import {EmptyRows, Message} from './components.jsx';
import './log-workspace.css';

// Both log sources supply presentation records; this page has no storage or business branch.
export function LogWorkspace({toolbar, notice, message, error, beforeTable, records, busy, loaded, footer}) {
  return <section className="pc-iam-audit-panel pc-log-workspace" aria-label="日志与事件">
    <div className="pc-log-toolbar">{toolbar}</div>
    {notice&&<p className="pc-iam-muted pc-log-source-notice" role="status">{notice}</p>}
    {message&&<Message error={error}>{message}</Message>}
    {beforeTable}
    <div className="pc-iam-table-wrap pc-log-records" role="region" aria-label="日志记录，可横向滚动" tabIndex={0}><table>
      <caption className="pc-iam-sr-only">日志与事件记录</caption>
      <thead><tr>{['时间（北京）','等级','来源 / 动作','内容 / 对象','详情'].map(label=><th key={label} scope="col">{label}</th>)}</tr></thead>
      <tbody>{records.map(record=><tr key={record.id}><td>{record.time||'—'}</td><td>{record.level||'—'}</td><td>{record.source||'—'}</td><td>{record.content}</td><td>{record.details}</td></tr>)}
        {!records.length&&<EmptyRows columns={5} busy={busy} loaded={loaded}/>}
      </tbody>
    </table></div>
    {footer&&<div className="pc-log-footer">{footer}</div>}
  </section>;
}
