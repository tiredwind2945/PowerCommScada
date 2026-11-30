import React, {useEffect, useRef, useState} from 'react';
import {ArrowClockwise, Cpu, DesktopTower, Gauge, HardDrives, Memory, Network} from '@phosphor-icons/react';
import {bytes, speed, percent, number, time, duration, buildSegments, createSystemInfoPoller} from './system-info.mjs';
import './system-info.css';

const tabs = [['资源概况', Gauge], ['硬件与系统', DesktopTower], ['磁盘与网络', HardDrives]];
const environments = {physical: '物理机', virtual: '虚拟机', container: '容器', unknown: '未知'};
const text = value => value === null || value === undefined || value === '' ? '不可用' : String(value);
function Table({label, heads, children}) { return <div className="pc-system-table"><table aria-label={label}><thead><tr>{heads.map(h => <th key={h}>{h}</th>)}</tr></thead><tbody>{children}</tbody></table></div>; }
function Empty({columns, children = '系统未提供可读取的数据'}) {return <tr><td colSpan={columns}>{children}</td></tr>;}
function Facts({title, children}) {return <section className="pc-system-panel"><h3>{title}</h3><dl className="pc-system-facts">{children.map(([label,value]) => <React.Fragment key={label}><dt>{label}</dt><dd>{value}</dd></React.Fragment>)}</dl></section>;}
function Card({label, Icon, value, detail, ratio, onClick}) {
  const content = <><span className="pc-system-card-label"><Icon size={19} aria-hidden="true"/>{label}</span><strong>{value}</strong><span className="pc-system-card-detail">{detail}</span>{ratio != null && <meter min="0" max="100" value={ratio} aria-valuetext={percent(ratio)} aria-label={`${label}占用`}/>}</>;
  return onClick ? <button className="pc-system-card" onClick={onClick}>{content}</button> : <div className="pc-system-card">{content}</div>;
}
function Trend({title, samples, fields, unit = 'percent', minutes}) {
  const [index, setIndex] = useState(null), ref = useRef(null);
  const maximum = unit === 'percent' ? 100 : Math.max(1024, ...samples.flatMap(row => fields.map(([key]) => row[key] || 0))) * 1.1;
  const selected = samples[index == null ? samples.length - 1 : Math.min(index, samples.length - 1)];
  const format = unit === 'percent' ? percent : speed;
  const select = event => {const box = ref.current.getBoundingClientRect();const age = (1 - Math.max(0,Math.min(1,(event.clientX-box.left)/box.width))) * minutes * 60;
    let closest = 0; samples.forEach((row,i) => {if (Math.abs(row.ageSeconds-age) < Math.abs(samples[closest].ageSeconds-age)) closest=i;}); setIndex(closest);};
  const key = event => {
    if (!['ArrowLeft','ArrowRight','Home','End'].includes(event.key) || !samples.length) return;
    event.preventDefault(); const current = index == null ? samples.length-1 : index;
    setIndex(event.key === 'Home' ? 0 : event.key === 'End' ? samples.length-1 : Math.max(0,Math.min(samples.length-1,current+(event.key==='ArrowLeft'?-1:1))));
  };
  const description = selected ? `${time(selected.sampledAt)}，${fields.map(([field,label])=>`${label} ${format(selected[field])}`).join('，')}` : '正在积累采样数据';
  return <section className="pc-system-panel pc-system-trend"><h3>{title}<span>{unit === 'percent' ? '%' : 'B/s'}</span></h3><div className="pc-system-plot" ref={ref} role="slider" tabIndex="0" aria-label={`${title}，使用左右方向键查看采样`} aria-valuemin="0" aria-valuemax={Math.max(0,samples.length-1)} aria-valuenow={index == null ? Math.max(0,samples.length-1) : Math.min(index, Math.max(0,samples.length-1))} aria-valuetext={description} onKeyDown={key} onPointerMove={select} onPointerDown={select}>
    <div className="pc-system-y-axis" aria-hidden="true"><span>{unit==='percent'?'100':bytes(maximum)}</span><span>{unit==='percent'?'50':bytes(maximum/2)}</span><span>0</span></div><svg viewBox="0 0 600 120" preserveAspectRatio="none" aria-hidden="true"><path className="pc-system-grid" d="M0 1H600 M0 55H600 M0 109H600"/>{fields.flatMap(([field],f) => buildSegments(samples,field,maximum,600,108,minutes*60).map((segment,i) => segment.length>1?<polyline key={`${field}-${i}`} className={`pc-system-line pc-system-line-${f}`} points={segment.map(p=>`${p[0]},${p[1]+1}`).join(' ')}/>:<circle key={`${field}-${i}`} className={`pc-system-dot pc-system-line-${f}`} cx={segment[0][0]} cy={segment[0][1]+1} r="2"/>))}{selected && <line className="pc-system-cursor" x1={600*(1-selected.ageSeconds/(minutes*60))} x2={600*(1-selected.ageSeconds/(minutes*60))} y1="0" y2="110"/>}</svg>
    <div className="pc-system-axis"><span>{minutes}分钟前</span><span>现在</span></div></div><div className="pc-system-legend">{fields.map(([field,label],i)=><span key={field}><i className={`pc-system-swatch-${i}`}/>{label}<strong>{format(selected?.[field])}</strong></span>)}<time>{selected ? time(selected.sampledAt) : '等待采样'}</time></div></section>;
}

export function SystemInfoWorkspace({onSessionExpired, context = {}}) {
  const [state,setState]=useState({}), [tab,setTab]=useState(0), [automatic,setAutomatic]=useState(true), [minutes,setMinutes]=useState(15), [all,setAll]=useState(false), [now,setNow]=useState(Date.now());
  const poller=useRef(null), callbacks=useRef(onSessionExpired);callbacks.current=onSessionExpired;
  useEffect(()=>{
    const p=createSystemInfoPoller({onState:value=>{setState(value);if(typeof value.automatic==='boolean')setAutomatic(value.automatic);},onExpired:()=>callbacks.current?.()});poller.current=p;
    const visibility=()=>p.visible(document.visibilityState!=='hidden');visibility();document.addEventListener('visibilitychange',visibility);
    const timer=setInterval(()=>setNow(Date.now()),1000);
    return()=>{p.close();poller.current=null;clearInterval(timer);document.removeEventListener('visibilitychange',visibility);};
  },[context.requestGeneration]);
  const info=state.info,metrics=state.metrics,latest=metrics?.latest,samples=(metrics?.samples||[]).filter(s=>s.ageSeconds<=minutes*60),system=info?.system||{},memory=latest?.memory||{},cpu=latest?.cpu||{};
  const lastTime=latest?.sampledAt,age=metrics?.sampleAgeSeconds*1000+(now-(state.receivedAt||now)),stale=lastTime&&age>15000;
  const disk=latest?.filesystems?.find(d=>d.id===latest.dataFilesystemId),last=samples.at(-1);
  const cleanup=metrics?.historyCleanup, mysqlDisk=cleanup?.mysqlDisk;
  const networks=latest?.networks?.filter(n=>all||!n.loopback)||[];
  const handleTabKey=event=>{if(!['ArrowLeft','ArrowRight','Home','End'].includes(event.key))return;event.preventDefault();const next=event.key==='Home'?0:event.key==='End'?2:(tab+(event.key==='ArrowLeft'?2:1))%3;setTab(next);event.currentTarget.parentElement.querySelectorAll('[role="tab"]')[next].focus();};
  return <section className="pc-system-info pc-maintenance pc-module-page" aria-label="系统信息">
    <header className="pc-system-toolbar pc-module-header pc-module-header--sticky"><div className="pc-tabs" role="tablist" aria-label="系统信息分类">{tabs.map(([label,TabIcon],i)=><button key={label} className="pc-tab" role="tab" id={`system-tab-${i}`} aria-controls={`system-panel-${i}`} aria-selected={i===tab} tabIndex={i===tab?0:-1} onKeyDown={handleTabKey} onClick={()=>setTab(i)}><TabIcon aria-hidden="true"/>{label}</button>)}</div><div className="pc-system-tools"><time title="北京时间 · UTC+8">{lastTime?time(lastTime):'等待采样'}</time><label><input type="checkbox" checked={automatic} onChange={e=>{setAutomatic(e.target.checked);poller.current?.automatic(e.target.checked);}}/>自动刷新</label><button className="pc-system-refresh" aria-label="刷新系统信息" title="刷新系统信息" disabled={state.busy} onClick={()=>poller.current?.refresh()}><ArrowClockwise size={18} aria-hidden="true"/></button></div></header>
    <div className="pc-module-body pc-module-body--inset">
    {state.error&&<p role="alert" className="pc-system-notice">{state.error}<button disabled={state.busy} onClick={()=>poller.current?.refresh()}>重试</button></p>}
    {metrics?.reason&&<p role="status" className="pc-system-notice">{metrics.reason}</p>}
    {stale&&<p role="status" className="pc-system-notice">数据已过期 · 最后采样 {time(lastTime,true)}</p>}
    {latest?.truncated&&<p role="status" className="pc-system-notice">设备数量或读取大小超过采集上限，当前仅显示部分数据。</p>}
    {!latest&&!state.denied&&<p role="status">{state.busy?'正在读取系统信息…':'正在等待服务端采样…'}</p>}
    {latest&&<>
      {system.environment==='container'&&<p className="pc-system-notice" role="status">当前为容器可见视图。系统计数可能包含宿主机资源，容器配额见“硬件与系统”。</p>}
      <div id={`system-panel-${tab}`} role="tabpanel" aria-labelledby={`system-tab-${tab}`}>
      {tab===0&&<>
        <div className="pc-system-cards"><Card label="CPU" Icon={Cpu} value={percent(cpu.usedPercent)} detail={cpu.reason||`${text(info?.cpu?.logicalProcessors)} 个逻辑处理器`} ratio={cpu.usedPercent}/><Card label="内存" Icon={Memory} value={percent(memory.usedPercent)} detail={memory.reason||`${bytes(memory.usedBytes)} / ${bytes(memory.totalBytes)}`} ratio={memory.usedPercent}/><Card label="磁盘空间" Icon={HardDrives} value={percent(disk?.usedPercent)} detail={disk?`${bytes(disk.usedBytes)} / ${bytes(disk.totalBytes)} · 数据目录 ${disk.mount}`:'服务数据目录所在分区不可用'} ratio={disk?.usedPercent} onClick={()=>setTab(2)}/><Card label="网络收发" Icon={Network} value={speed(last?.networkRxBytesPerSecond)} detail={`接收 ↑ · 发送 ↓ ${speed(last?.networkTxBytesPerSecond)}`} onClick={()=>setTab(2)}/></div>
        <div className="pc-system-trend-tools"><span>最近趋势</span><select aria-label="趋势时间范围" value={minutes} onChange={e=>{const value=Number(e.target.value);setMinutes(value);poller.current?.window(value);}}><option value="5">最近5分钟</option><option value="15">最近15分钟</option></select><span>本次采集开始 {time(metrics.startedAt)}</span></div>
        <div className="pc-system-trends"><Trend title="CPU 使用率" samples={samples} fields={[["cpuPercent","CPU"]]} minutes={minutes}/><Trend title="内存占用" samples={samples} fields={[["memoryPercent","内存"]]} minutes={minutes}/><Trend title="磁盘读写" samples={samples} fields={[["diskReadBytesPerSecond","读取"],["diskWriteBytesPerSecond","写入"]]} unit="bytes" minutes={minutes}/><Trend title="网络收发" samples={samples} fields={[["networkRxBytesPerSecond","接收"],["networkTxBytesPerSecond","发送"]]} unit="bytes" minutes={minutes}/></div>
        <section className="pc-system-panel"><h3>服务进程 <span title="以一个逻辑处理器为100%，多线程进程可能超过100%">CPU 按单核计</span></h3><Table label="服务进程占用" heads={['服务','进程号','状态','CPU','常驻内存','运行时长']}>{latest.processes.length?latest.processes.map(p=><tr key={`${p.id}:${p.identity}`}><td>{p.name}</td><td>{p.id}</td><td>{({R:'运行中',S:'运行（等待）',D:'内核等待',T:'已停止',t:'调试停止',Z:'僵尸'})[p.state]||text(p.state)}</td><td>{percent(p.cpuPercent)}</td><td>{bytes(p.rssBytes)}</td><td>{duration(p.uptimeSeconds)}</td></tr>):<Empty columns={6}>未找到可核验身份的本部署进程</Empty>}</Table></section>
      </>}
      {tab===1&&<div className="pc-system-fact-grid">
        <Facts title="操作系统">{[['主机名',text(system.hostname)],['运行环境',environments[system.environment]||'未知'],['操作系统',text(system.os)],['内核版本',text(system.kernel)],['系统架构',text(system.architecture)],['开机时间',time(system.bootedAt,true)],['运行时长',duration(latest.uptimeSeconds)]]}</Facts>
        <Facts title="处理器">{[['型号',text(info?.cpu?.model)],['插槽 / 核心 / 逻辑处理器',`${text(info?.cpu?.sockets)} / ${text(info?.cpu?.cores)} / ${text(info?.cpu?.logicalProcessors)}`],['CPU 使用率',percent(cpu.usedPercent)],['系统负载（1 / 5 / 15分钟）',cpu.load?.length===3?cpu.load.map(n=>number(n,2)).join(' / '):'不可用']]}</Facts>
        <Facts title="内存与交换空间">{[['物理内存总量',bytes(memory.totalBytes)],['已用内存',bytes(memory.usedBytes)],['可用内存',bytes(memory.availableBytes)],['交换空间总量',bytes(memory.swapTotalBytes)],['交换空间已用',bytes(memory.swapUsedBytes)]]}</Facts>
        <Facts title="温度">{info?.temperature?.items?.length?info.temperature.items.map((v,i)=>[`${v.name||'传感器'} ${i+1}`,`${number(v.celsius)} °C`]):[['传感器',info?.temperature?.reason||'系统未提供可读取的温度']]}</Facts>
        {system.environment==='container'&&<Facts title="容器配额（cgroup v2）">{[['CPU配额 / 周期（微秒）',text(system.cpuQuota)],['CPU集合',text(system.cpuSet)],['内存上限',system.memoryLimit==='max'?'未限制':bytes(system.memoryLimit)],['当前内存',bytes(system.memoryCurrent)]]}</Facts>}
      </div>}
      {tab===2&&<div className="pc-system-details">
        {cleanup&&<Facts title="历史保留">{[
          ['自动清理',({disabled:'已关闭',idle:'等待过期数据',running:'扫描和清理中',blocked:'受阻',reconciling:'核对上次提交'})[cleanup.state]||'等待采样'],
          ['最近清理成功',time(cleanup.lastSuccessAt,true)],
          ['最老待清理数据逾期',cleanup.state==='disabled'||cleanup.overdueSeconds==null?'—':Number(cleanup.overdueSeconds)>0&&Number(cleanup.overdueSeconds)<60?'不足 1 分钟':duration(Number(cleanup.overdueSeconds))],
          ...(cleanup.reason?[['阻塞原因',cleanup.reason]]:[]),
          ['MySQL 数据卷',mysqlDisk?.availablePercent==null?'不可观测':`${({warning:'预警',critical:'严重'})[mysqlDisk.state]||'正常'} · 可用 ${percent(mysqlDisk.availablePercent)} · ${bytes(mysqlDisk.availableBytes)}`],
        ]}</Facts>}
        <section className="pc-system-panel"><h3>文件系统</h3><Table label="文件系统容量" heads={['挂载点','设备 / 类型','用途','容量','已用','可用','占用']}>{latest.filesystems.length?latest.filesystems.map(d=><tr key={d.id} className={d.uses?.length?'pc-system-important':''}><td><span className="pc-system-path" title={d.mount}>{d.mount}</span></td><td><span className="pc-system-path" title={d.device}>{d.device}</span><small>{d.type}</small></td><td>{d.uses?.map(u=>u==='data'?'数据':'日志').join('、')||'—'}</td><td>{bytes(d.totalBytes)}</td><td>{bytes(d.usedBytes)}</td><td>{bytes(d.availableBytes)}</td><td>{percent(d.usedPercent)}{d.reason&&<small>{d.reason}</small>}</td></tr>):<Empty columns={7}>{latest.filesystemStatus?.reason}</Empty>}</Table></section>
        <section className="pc-system-panel"><h3>块设备读写 <span>趋势合计仅包含底层设备</span></h3><Table label="块设备读写速率" heads={['设备','读取','写入']}>{latest.blockDevices.length?latest.blockDevices.map(d=><tr key={d.id}><td>{d.name}</td><td>{speed(d.readBytesPerSecond)}</td><td>{speed(d.writeBytesPerSecond)}</td></tr>):<Empty columns={3}>{latest.blockStatus?.reason}</Empty>}</Table></section>
        <section className="pc-system-panel"><h3>网络接口 <label><input type="checkbox" checked={all} onChange={e=>setAll(e.target.checked)}/>显示全部</label></h3><Table label="网络接口占用" heads={['接口','状态','地址','链路速率','接收','发送','错误（收/发）','丢包（收/发）']}>{networks.length?networks.map(n=><tr key={`${n.id}:${n.identity}`}><td>{n.name}</td><td>{({up:'已连接',down:'未连接',unknown:'未知',dormant:'休眠',lowerlayerdown:'下层未连接'})[n.state]||text(n.state)}</td><td>{n.addresses?.length?n.addresses.map(a=><span className="pc-system-address" key={a}>{a}</span>):'不可用'}</td><td>{Number(n.speedMbps)>0?`${number(Number(n.speedMbps))} Mbps`:'不可用'}</td><td>{speed(n.rxBytesPerSecond)}</td><td>{speed(n.txBytesPerSecond)}</td><td>{text(n.rxErrors)} / {text(n.txErrors)}</td><td>{text(n.rxDropped)} / {text(n.txDropped)}</td></tr>):<Empty columns={8}>{latest.networkStatus?.reason}</Empty>}</Table></section>
      </div>}
      </div>
    </>}
    </div>
  </section>;
}
