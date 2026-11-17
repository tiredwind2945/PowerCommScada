import React from 'react';
import {ArrowClockwise} from '@phosphor-icons/react/ArrowClockwise';

export function AuditRefresh({disabled, onRefresh, label = '刷新授权与数据'}) {
  return <button className="pc-iam-refresh" type="button" aria-label={label} title={label} disabled={disabled} onClick={onRefresh}><ArrowClockwise size={18} aria-hidden="true"/></button>;
}

export const utcTime = value => value ? value.replace('T', ' ').replace(/\.000Z$/, ' UTC').replace(/Z$/, ' UTC') : '—';
export function StatusBadge({enabled, label}) {
  return <span className={`pc-iam-badge ${enabled ? 'is-enabled' : ''}`}>{label || (enabled ? '启用' : '停用')}</span>;
}
export function TechnicalDetails({record, id, children}) {
  return <details className="pc-iam-technical"><summary>标识与版本详情</summary><dl><div><dt>稳定标识</dt><dd className="pc-iam-id">{id}</dd></div>{record?.rowVersion && <div><dt>行版本</dt><dd>{record.rowVersion}</dd></div>}{record?.authzVersion && <div><dt>授权版本</dt><dd>{record.authzVersion}</dd></div>}{record?.createdAt && <div><dt>创建时间</dt><dd>{utcTime(record.createdAt)}</dd></div>}{record?.updatedAt && <div><dt>更新时间</dt><dd>{utcTime(record.updatedAt)}</dd></div>}</dl>{children}</details>;
}
export function EmptyRows({columns, busy, loaded}) {
  return <tr><td colSpan={columns} className="pc-iam-empty">{busy ? '正在读取…' : loaded ? '没有匹配记录' : '尚未取得当前获授权数据'}</td></tr>;
}
export function Message({error = false, children}) {
  return <p className={`pc-iam-message ${error ? 'is-error' : ''}`} role={error ? 'alert' : 'status'} aria-live="polite">{children}</p>;
}
