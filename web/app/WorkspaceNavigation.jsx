import React from 'react';
import {ArrowsLeftRight, ChartLine, DesktopTower, FileText, GearSix, House, ListChecks, Monitor, Wrench} from '@phosphor-icons/react';
const groupNames = {configuration: '工程配置', runtime: '运行监控', maintenance: '调试维护', workspaces: '工作区'};
const businessNames = {forward: '采集转发', auxiliary: '辅控系统', central: '集控系统'};
const navigationIcons = {home: House, acquisition: DesktopTower, points: ListChecks, forwarding: ArrowsLeftRight, status: Wrench, logs: FileText, settings: GearSix, ops: Monitor, engineering: GearSix, diagnostics: Wrench};
export function WorkspaceNavigation({items, modules, path, onNavigate, onBack, id, children, business, locked = false}) {
  const visible = items.filter(item => !item.module || modules.includes(item.module));
  const groups = Object.keys(groupNames).filter(group => visible.some(item => (item.group || 'workspaces') === group));
  return <nav id={id} className="pc-app-navigation" aria-label="工作导航">
    {businessNames[business] && <div className="pc-navigation-business"><span>当前业务</span><strong>{businessNames[business]}</strong></div>}
    {onBack && <button id="back-to-workspaces" className="pc-workspace-back" onClick={onBack}>← 返回工作区</button>}
    {groups.map(group => <section className="pc-navigation-group" key={group} aria-label={groupNames[group]}>
      <h2>{groupNames[group]}</h2>{visible.filter(item => (item.group || 'workspaces') === group).map(item => {
        const Icon = navigationIcons[item.id] || ChartLine;
        const disabled = locked && item.path !== path;
        return <a key={item.id} href={disabled ? undefined : item.path} aria-disabled={disabled || undefined} tabIndex={disabled ? -1 : undefined} title={disabled ? '请先完成并生成工程' : undefined} aria-current={path === item.path ? 'page' : undefined} onClick={event => {event.preventDefault(); if (!disabled) onNavigate(item.path);}}><Icon size={19} aria-hidden="true"/><span>{item.label}</span></a>;
      })}
    </section>)}
    {children}
  </nav>;
}
