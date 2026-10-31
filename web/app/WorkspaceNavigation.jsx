import React from 'react';
const groupNames = {runtime: '运行监控', configuration: '工程配置', maintenance: '调试维护', workspaces: '工作区'};
export function WorkspaceNavigation({items, modules, path, onNavigate, onBack, id, children}) {
  const visible = items.filter(item => !item.module || modules.includes(item.module));
  const groups = Object.keys(groupNames).filter(group => visible.some(item => (item.group || 'workspaces') === group));
  return <nav id={id} className="pc-app-navigation" aria-label="工作导航">
    {onBack && <button id="back-to-workspaces" className="pc-workspace-back" onClick={onBack}>← 返回工作区</button>}
    {groups.map(group => <section className="pc-navigation-group" key={group} aria-label={groupNames[group]}>
      <h2>{groupNames[group]}</h2>{visible.filter(item => (item.group || 'workspaces') === group).map(item =>
        <a key={item.id} href={item.path} aria-current={path === item.path ? 'page' : undefined} onClick={event => {event.preventDefault(); onNavigate(item.path);}}>{item.label}</a>)}
    </section>)}
    {children}
  </nav>;
}
