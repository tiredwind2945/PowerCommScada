import React, {useEffect,useState} from 'react';
import {ArrowsLeftRight, ChartLine, DesktopTower, FileText, GearSix, House, ListChecks, Monitor, Wrench} from '@phosphor-icons/react';
const groupNames = {configuration: '工程配置', runtime: '运行监控', maintenance: '调试维护', workspaces: '工作区'};
const businessNames = {forward: '采集转发', auxiliary: '辅控系统', central: '集控系统'};
const navigationIcons = {home: House, acquisition: DesktopTower, points: ListChecks, forwarding: ArrowsLeftRight, status: Wrench, logs: FileText, settings: GearSix, ops: Monitor, engineering: GearSix, diagnostics: Wrench};
function NavigationClock(){
  const [now,setNow]=useState(()=>new Date());
  useEffect(()=>{const timer=setInterval(()=>setNow(new Date()),1000);return()=>clearInterval(timer);},[]);
  return <footer className="pc-navigation-clock" aria-label="当前时间与时区"><span>北京时间 · UTC+8</span><time dateTime={now.toISOString()}>{now.toLocaleDateString('zh-CN',{timeZone:'Asia/Shanghai',year:'numeric',month:'2-digit',day:'2-digit'})}<strong>{now.toLocaleTimeString('zh-CN',{timeZone:'Asia/Shanghai',hour12:false})}</strong></time></footer>;
}
export function WorkspaceNavigation({items, modules, path, onNavigate, onBack, id, children, business, locked = false}) {
  const visible = items.filter(item => !item.module || modules.includes(item.module));
  const groups = Object.keys(groupNames).filter(group => visible.some(item => (item.group || 'workspaces') === group));
  return <nav id={id} className={`pc-app-navigation${business==='forward'?' pc-app-navigation--forward':''}`} aria-label="工作导航">
    {businessNames[business] && <div className="pc-navigation-business"><span>当前业务</span><strong>{businessNames[business]}</strong></div>}
    {onBack && <button id="back-to-workspaces" className="pc-workspace-back" onClick={onBack}>← 返回工作区</button>}
    {groups.map(group => <section className="pc-navigation-group" key={group} aria-label={groupNames[group]}>
      <h2>{groupNames[group]}</h2>{visible.filter(item => (item.group || 'workspaces') === group).map(item => {
        const Icon = navigationIcons[item.id] || ChartLine;
        const disabled = locked && item.path !== path;
        return <React.Fragment key={item.id}><a href={disabled ? undefined : item.path} aria-disabled={disabled || undefined} tabIndex={disabled ? -1 : undefined} title={disabled ? '请先完成并生成工程' : undefined} aria-current={path === item.path ? 'page' : undefined} onClick={event => {event.preventDefault(); if (!disabled) {if (business==='forward' && item.path==='/ops' && path==='/ops') globalThis.dispatchEvent(new Event('powercomm:forward-runtime-overview'));onNavigate(item.path, business==='central' && item.path==='/ops' ? () => globalThis.dispatchEvent(new Event('powercomm:central-runtime-overview')) : undefined);}}}><Icon size={19} aria-hidden="true"/><span>{item.label}</span></a>{business==='forward'&&item.path==='/ops'&&<div id="forward-runtime-navigation"/>}{business==='central'&&item.path==='/ops'&&<div id="central-runtime-navigation"/>}</React.Fragment>;
      })}
    </section>)}
    {children}
    {business==='forward'&&<NavigationClock/>}
  </nav>;
}
