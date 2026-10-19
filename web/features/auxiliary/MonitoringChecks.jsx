import React,{useState} from 'react';
import {monitoringCheckLabels as labels} from './monitoring-checks.mjs';
import {pointTypes} from '../equipment/model.mjs';

export function MonitoringRoleChecks({report}){
  return <>{report.issues.length>0&&<ul className="pc-monitoring-findings">{report.issues.map((issue,index)=><li key={index}>{issue.message}</li>)}</ul>}
    <table aria-label="专用监视角色核验"><thead><tr><th>角色与要求</th><th>稳定绑定与原值语义</th><th>采集来源</th><th>核验结果</th></tr></thead><tbody>{report.roles.map(role=><tr key={role.id} data-check-status={role.status}>
      <td><strong>{role.label}</strong><small>{role.required?'必需':'选配'} · {role.types.map(t=>pointTypes[t]).join(' / ')} · {role.units.map(u=>u||'无单位').join(' / ')}</small></td>
      <td>{role.configured?<><code>槽：{role.slotId}</code><code>点：{role.pointId||'未绑定'}</code>{role.point&&<span>{role.point.name} · {pointTypes[role.point.type]} · {role.point.unit||'无单位'}</span>}{role.types.includes('single_point')&&<small>{typeof role.activeValue==='boolean'?`${role.on} = ${role.activeValue}；${role.off} = ${!role.activeValue}`:'极性尚未确认'}</small>}</>:'未配置此角色'}</td>
      <td>{role.source?<><code>通道：{role.source.channelId}</code><code>节点：{role.source.nodeId||'未核验'}</code><small>输入绑定：{role.source.bindingId} · IOA {role.source.ioa} · 类型 {role.source.typeId}</small></>:role.point?'来源需核对':'—'}</td>
      <td><strong>{labels[role.status]}</strong>{role.findings.map((finding,index)=><small key={index}>{finding.message}</small>)}</td>
    </tr>)}</tbody></table>
    <p className="pc-equipment-muted">核验的是草稿定义与采集归属。点流质量、实际接线、平台接口和现场互操作仍须在授权发布后验证。</p></>;
}
export function MonitoringDirectoryChecks({reports,directory,busy,canCheck,evidence,onCheck,onOpen}){
  const [station,setStation]=useState(''),[onlyIssues,setOnlyIssues]=useState(true),[page,setPage]=useState(0);
  const filtered=reports.filter(r=>(!station||r.device.stationId===station)&&(!onlyIssues||r.status!=='checked'));
  const pages=Math.max(1,Math.ceil(filtered.length/10)),current=Math.min(page,pages-1),visible=filtered.slice(current*10,current*10+10);
  if(!reports.length)return null;
  return <section className="pc-card-checks pc-monitoring-checks" aria-label="专用监视接入核对"><div className="pc-equipment-subheading"><h3>专用监视接入核对</h3><button type="button" disabled={!canCheck||busy} onClick={onCheck}>核验全部角色与采集来源</button></div>
    <p>全目录专用设备 {reports.length} 台 · {Object.entries(labels).filter(([key])=>key!=='optional').map(([key,label])=>`${label} ${reports.filter(r=>r.status===key).length}`).join(' · ')}</p>
    <p role="status" className="pc-equipment-muted">{evidence?`草稿核验快照：修订 ${evidence.revisionRowVersion} · 目录 ${evidence.directoryRowVersion} · ${evidence.points.length} 点 / ${evidence.channels.length} 通道。`:'尚未完成可读点表与通道表的同版本核验。'} 本地修改会立即更新检查；保存或刷新后需重新核验。核验需要设备、点表及通道读取权限；每类可读目录最多2,000条。结果不代表运行状态或现场验收。</p>
    <details><summary>查看专用设备缺项与绑定</summary><div className="pc-monitoring-check-filters"><label>核对站点<select aria-label="核对站点" value={station} onChange={e=>{setStation(e.target.value);setPage(0);}}><option value="">全部站点</option>{directory.stations.map(s=><option key={s.stationId} value={s.stationId}>{s.name} · {s.stationId}</option>)}</select></label><label className="pc-equipment-check"><input type="checkbox" checked={onlyIssues} onChange={e=>{setOnlyIssues(e.target.checked);setPage(0);}}/>只看缺项 / 待核验 / 需确认</label></div>
      <table aria-label="专用设备核对清单"><thead><tr><th>设备 / 专用类型</th><th>状态</th><th>待处理项目</th><th>修正配置</th></tr></thead><tbody>{visible.map(report=>{const findings=[...report.issues.map(i=>i.message),...report.roles.filter(r=>['missing','unverified'].includes(r.status)).map(r=>`${r.label}：${r.findings.map(f=>f.message).join('；')}`)];return <tr key={report.device.equipmentId}><td><strong>{report.device.name}</strong><code>{report.device.equipmentId}</code><small>{report.profile?.label||'未知类型'} · {report.device.configurationStatus==='ready'?'已组态':'待组态'}</small></td><td>{labels[report.status]}</td><td>{findings.length>0&&<small>共 {findings.length} 项，详情逐项列出</small>}{findings.slice(0,3).map((message,index)=><small key={index}>{message}</small>)}{report.status==='checked'&&<small>已配置角色与拓扑未发现缺项；选配未配 {report.roles.filter(r=>r.status==='optional').length} 项</small>}</td><td><button type="button" aria-label={`查看${report.device.name}核对详情 · ${report.device.equipmentId}`} onClick={()=>onOpen(report.device.equipmentId)}>查看并修正</button></td></tr>;})}</tbody></table>
      {!visible.length&&<p>{station&&!directory.stations.some(s=>s.stationId===station)?'所选站点已移除，请重新选择。':'当前筛选范围没有待显示设备。'}</p>}
      <div className="pc-equipment-actions"><button type="button" disabled={current===0} onClick={()=>setPage(current-1)}>上一页核对设备</button><span>{filtered.length} 台 · 第 {current+1} / {pages} 页 · 每页10台</span><button type="button" disabled={current+1>=pages} onClick={()=>setPage(current+1)}>下一页核对设备</button></div>
    </details>
  </section>;
}
