import React, {useEffect, useMemo, useState} from 'react';
import {Plus} from '@phosphor-icons/react';
import {createDestination, protocolLabels, validateConfiguration, literalIp, validAllowedClientAddresses} from './model.mjs';
import {ForwardingUnknownSave} from './ForwardingUI.jsx';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {IpAddressInput} from '../../shared/ui/IpAddressInput.jsx';
import './simple-forwarding.css';

export function quickDestination(protocol, nodes, destinations) {
  const destination = createDestination(protocol, nodes.length === 1 ? nodes[0] : '');
  let number = 1;
  while (destinations.some(item => item.name === `转发目标 ${number}`)) number++;
  destination.name = `转发目标 ${number}`;
  destination.enabled = !!destination.nodeId;
  if (protocol === 'udpSender') {
    Object.assign(destination.udpSender, {remoteAddress:'',remotePort:9300,localAddress:'0.0.0.0',payloadProfileId:'ev8000.point.v1',stationId:0,timestampZone:'Asia/Shanghai',missingSourceTime:'sendTime',ackMode:'none'});
    destination.qualityLossPolicy='allowWithDiagnostic';destination.sendPolicy.mode='everyUpdate';
  } else {
    destination.iec104Server.allowedClientAddresses=[''];
    const used = new Set(destinations.filter(item => item.nodeId === destination.nodeId && item.protocol !== 'udpSender').map(item => item[item.protocol].port));
    while (used.has(destination.iec104Server.port) && destination.iec104Server.port < 65535) destination.iec104Server.port++;
  }
  return destination;
}

// Local dialogs apply one complete row to the parent's draft. Only the parent saves.
export function SimpleForwarding({context, page, configuration, nodes, sourceReady, editable, busy, conflict, unknown, rcdPending, accessBlocked, dirty, errors, message, runtimeTarget, selectionView=false, selectedId='', onView, onSelect, onLoad, onSources, onSave, onPublish, onSelectPoints, onVerify, onCopy, onDiscardBlocked, onRemove, onAdvanced, onCommitTarget, onEditorPending, editorReset, baseline='', children}) {
  const [editor,setEditor]=useState(null),[error,setError]=useState(''),[remove,setRemove]=useState(null);
  useEffect(()=>{setEditor(null);setError('');setRemove(null);},[editorReset]);
  useEffect(()=>{onEditorPending?.(!!editor);return()=>onEditorPending?.(false);},[!!editor,onEditorPending]);
  const locked=busy||!!unknown||rcdPending||accessBlocked;
  const close=()=>{setEditor(null);setError('');};
  const open=(target)=>{setEditor({creating:!target,value:target?structuredClone(target):quickDestination('iec104Server',nodes,configuration.destinations)});setError('');};
  const target=editor?.value;
  const patch=values=>{setEditor(current=>({...current,value:{...current.value,...values}}));setError('');};
  const settings=values=>patch({[target.protocol]:{...target[target.protocol],...values}});
  const setting=(label,key,min,max)=><label>{label}<input aria-label={label} type="number" min={min} max={max} value={target[target.protocol][key]} disabled={!editable} onChange={event=>settings({[key]:event.target.value===''?'':Number(event.target.value)})}/></label>;
  function apply(){
    if(!editable)return;
    const candidate={...target,name:target.name.trim()};
    const destinations=editor.creating?[...configuration.destinations,candidate]:configuration.destinations.map(item=>item.destinationId===candidate.destinationId?candidate:item);
    const issues=validateConfiguration({schemaVersion:2,projectId:configuration.projectId,destinations,mappings:[],iec104Ranges:[]});
    if(!candidate.nodeId||!nodes.includes(candidate.nodeId)){setError('请选择已核验的执行节点。');return;}
    if(!literalIp(candidate[candidate.protocol][candidate.protocol==='udpSender'?'remoteAddress':'listenAddress'])){setError('请填写有效的 IPv4 或 IPv6 地址。');return;}
    if(candidate.protocol==='iec104Server'&&(editor.creating||Object.hasOwn(candidate.iec104Server,'allowedClientAddresses'))&&!validAllowedClientAddresses(candidate.iec104Server.allowedClientAddresses)){setError('请填写有效且不重复的接收方 IP。');return;}
    if(issues.length){setError(issues[0]);return;}
    onCommitTarget(candidate,editor.creating);close();
  }
  const targetRows=useMemo(()=>{
    if(!configuration)return new Map();
    const previous=baseline?JSON.parse(baseline):{destinations:[],mappings:[],iec104Ranges:[]};
    const group=value=>{const rows=new Map((value.destinations||[]).map(item=>[item.destinationId,{destination:item,mappings:[],ranges:[]}]));for(const mapping of value.mappings||[])rows.get(mapping.destinationId)?.mappings.push(mapping);for(const range of value.iec104Ranges||[])rows.get(range.destinationId)?.ranges.push(range);return rows;};
    const saved=group(previous),current=group(configuration);
    return new Map([...current].map(([id,row])=>[id,{count:row.mappings.length,saved:saved.has(id)&&JSON.stringify(saved.get(id))===JSON.stringify(row)}]));
  },[configuration,baseline]);
  return <section className={`sf-page sf-page--central${context.localForward?' sf-page--local-forward':''}`} aria-label="转发配置">
    <div className="sf-workspace-bar"><nav className="pc-tabs sf-workspace-tabs" aria-label="转发配置内容">
      <button type="button" className="pc-tab" aria-current={!selectionView?'page':undefined} disabled={locked} onClick={()=>onView?.(false)}>转发配置</button>
      <button type="button" className="pc-tab" aria-current={selectionView?'page':undefined} disabled={locked} onClick={()=>onView?.(true)}>转发点维护</button>
    </nav><div className="sf-actions">{onAdvanced&&!context.localForward&&<details className="sf-more"><summary aria-label="更多转发配置">更多</summary><button type="button" disabled={locked} onClick={onAdvanced}>详细转发配置</button></details>}<button type="button" disabled={locked||dirty||!context.revisionId} onClick={onLoad}>刷新</button>{context.localForward&&configuration&&!selectionView&&<button type="button" className="sf-primary" disabled={!editable||rcdPending||configuration.destinations.length>=100||!sourceReady} onClick={()=>open(null)}><Plus size={16} aria-hidden="true"/>添加转发目标</button>}</div></div>
    {context.publicationDenied&&<p className="sf-error" role="status">当前账号没有发布权限；请联系具有发布权限的管理员。</p>}
    {rcdPending&&<p className="sf-message" role="status">请先完成或取消当前文件导入，再保存与发布。</p>}
    {message&&message!=='选择工程草稿后配置转发目标。'&&<p role="status" className={conflict||unknown?'sf-message sf-error':'sf-message'}>{message}</p>}
    {runtimeTarget&&<p className="sf-message">来自运行排障：{context.runtimeReference.name}。{runtimeTarget.status==='found'?'已选中对应目标。':runtimeTarget.message} <button type="button" disabled={locked||dirty} onClick={context.onReturnRuntime}>返回运行排障</button></p>}
    {unknown&&(context.localForward?<div className="pc-forwarding-warning"><p>保存结果尚未确认，请读取当前配置和运行状态。</p><button type="button" disabled={busy} onClick={onVerify}>读取当前配置</button></div>:<ForwardingUnknownSave operationId={unknown.operationId} busy={busy} onVerify={onVerify} onCopy={onCopy}/>)}
    {accessBlocked&&<button type="button" disabled={busy} onClick={onDiscardBlocked}>放弃受限的本地未保存配置</button>}
    {errors.length>0&&<ul className="sf-error" aria-label="转发配置检查问题">{errors.map((issue,i)=><li key={`${i}:${issue}`}>{issue}</li>)}</ul>}
    {!configuration&&!busy&&<div className="sf-empty">转发配置未读取。<button type="button" disabled={locked||conflict} onClick={onLoad}>重新读取</button></div>}
    {configuration&&(selectionView?<div className="sf-point-layout"><aside aria-label="转发目标"><strong>转发目标</strong><nav aria-label="选择转发目标">{configuration.destinations.map(item=><button type="button" key={item.destinationId} aria-pressed={selectedId===item.destinationId} disabled={locked} onClick={()=>onSelect(item.destinationId)}>{item.name}</button>)}</nav>{!configuration.destinations.length&&<button type="button" className="sf-primary" disabled={!editable||!sourceReady} onClick={()=>open(null)}><Plus size={16}/>添加转发目标</button>}</aside><div className="sf-point-content">{children}</div></div>:<div className="sf-region">
      {!context.localForward&&<div className="sf-target-toolbar"><span>{configuration.destinations.length} 个转发目标</span><button type="button" className="sf-primary" disabled={!editable||rcdPending||configuration.destinations.length>=100||!sourceReady} onClick={()=>open(null)}><Plus size={16} aria-hidden="true"/>添加转发目标</button></div>}
      {!sourceReady&&!busy&&<p className="sf-message">采集点读取未完成。<button type="button" disabled={conflict||!!unknown||rcdPending} onClick={onSources}>重新读取采集点</button></p>}
      {configuration.destinations.length?<div className="sf-target-table-wrap"><table className="sf-target-table"><thead><tr><th>目标名称</th><th>转发协议</th><th>连接地址</th><th>转发点数</th><th>配置状态</th><th>操作</th></tr></thead><tbody>{configuration.destinations.map(item=>{const address=item.protocol==='udpSender'?`${item.udpSender.remoteAddress}:${item.udpSender.remotePort}`:`${item[item.protocol].listenAddress}:${item[item.protocol].port}`;const count=targetRows.get(item.destinationId).count+(page?.partial?(page.mappingCounts?.[item.destinationId]||0):0);const normal=['iec104Server','udpSender'].includes(item.protocol);return <tr key={item.destinationId}><td><button type="button" className="sf-name-link" disabled={locked||!normal} onClick={()=>open(item)}>{item.name}</button><small>{item.nodeId||'待分配节点'}</small></td><td>{item.protocol==='iec104Server'?'IEC 104':item.protocol==='udpSender'?'UDP':protocolLabels[item.protocol]}</td><td><span>{address}</span>{item.protocol==='iec104Server'&&<><small>公共地址 {item.iec104Server.commonAddress}</small><small>{item.iec104Server.allowedClientAddresses?.length?`允许接收方 ${item.iec104Server.allowedClientAddresses.join('、')}`:'未设置接收方限制'}</small></>}</td><td><button className="sf-name-link" type="button" disabled={locked||!normal} aria-label={`维护${item.name}的转发点`} onClick={()=>onSelectPoints(item.destinationId)}>{count} 点</button></td><td><span className="sf-target-status">{targetRows.get(item.destinationId).saved?'已保存':'待保存'}</span><small>{item.enabled?'草稿启用':'草稿停用'}</small></td><td><div className="sf-row-actions"><button type="button" disabled={!editable||rcdPending||!normal} onClick={()=>open(item)} aria-label={`编辑${item.name}`}>编辑</button><button type="button" disabled={locked||!normal} onClick={()=>onSelectPoints(item.destinationId)}>选点</button><button type="button" disabled={!editable||rcdPending} onClick={()=>setRemove(item)} aria-label={`移除${item.name}`}>移除</button></div></td></tr>;})}</tbody></table></div>:<div className="sf-empty">还没有转发目标</div>}
    </div>)}
    <p className="sf-publication-note">{context.localForward?'保存并生效会应用完整配置，采集连接可能短暂重连。':'发布会应用完整工程配置，采集连接可能短暂重连。'}</p>
    <div className="sf-local-actions" role="group" aria-label="转发配置操作">{configuration&&<span>{configuration.destinations.length} 个转发目标</span>}{context.localForward?<button className="sf-primary" type="button" disabled={!editable||!dirty||rcdPending||accessBlocked||!!errors.length} onClick={onSave}>保存并生效</button>:<><button type="button" disabled={!editable||!dirty||rcdPending||accessBlocked} onClick={onSave}>保存草稿</button><button className="sf-primary" type="button" disabled={!editable||!page||rcdPending||accessBlocked||context.publicationDenied||!!errors.length} onClick={onPublish}>检查与发布</button></>}</div>
    {editor&&configuration&&<Dialog title={editor.creating?'添加转发目标':'编辑转发目标'} onClose={close} busy={locked} footer={<><span className="sf-apply-note">{context.localForward?'确定后还需保存并生效。':'确定后还需保存草稿，发布后生效。'}</span><button type="button" disabled={locked} onClick={close}>取消</button><button type="button" className="eg-button primary" disabled={!editable||rcdPending} onClick={apply}>{editor.creating?'添加':'确定'}</button></>}><div className="sf-target-form" onKeyDown={event=>{if(event.key==='Enter'&&event.target.tagName==='INPUT'&&!event.nativeEvent.isComposing){event.preventDefault();apply();}}}>
      <div className="sf-form-grid"><label>目标名称<input aria-label="目标名称" maxLength={128} value={target.name} disabled={!editable} onChange={event=>patch({name:event.target.value})}/></label><label>转发协议<select aria-label="转发协议" value={target.protocol} disabled={!editable||!editor.creating} onChange={event=>{const fresh=quickDestination(event.target.value,nodes,configuration.destinations);setEditor(current=>({...current,value:{...fresh,destinationId:current.value.destinationId,name:current.value.name,nodeId:current.value.nodeId}}));setError('');}}><option value="iec104Server">IEC 104</option><option value="udpSender">UDP</option></select></label>
      <label className="sf-form-address">{target.protocol==='udpSender'?'接收方 IP':'本机监听 IP'}<IpAddressInput aria-label={target.protocol==='udpSender'?'接收方 IP':'本机监听 IP'} value={target[target.protocol][target.protocol==='udpSender'?'remoteAddress':'listenAddress']} disabled={!editable} onChange={value=>settings({[target.protocol==='udpSender'?'remoteAddress':'listenAddress']:value})}/></label>
      {target.protocol==='iec104Server'&&<>{setting('监听端口','port',1,65535)}{setting('公共地址 CA','commonAddress',1,65535)}</>}
      {nodes.length!==1&&<label>执行节点<select aria-label="执行节点" value={target.nodeId} disabled={!editable||(!editor.creating&&configuration.mappings.some(mapping=>mapping.destinationId===target.destinationId))||configuration.iec104Ranges.some(range=>range.destinationId===target.destinationId)} onChange={event=>patch({nodeId:event.target.value,enabled:!!event.target.value})}><option value="">请选择节点</option>{target.nodeId&&!nodes.includes(target.nodeId)&&<option value={target.nodeId}>{target.nodeId}（来源尚未核验）</option>}{nodes.map(node=><option key={node} value={node}>{node}</option>)}</select></label>}</div>
      {target.protocol==='iec104Server'&&<div className="sf-allowed-clients"><strong>允许连接的接收方 IP</strong><p>只有列出的来源 IP 可以连接；经过 NAT 时请填写本机实际看到的来源地址。</p>{!Object.hasOwn(target.iec104Server,'allowedClientAddresses')&&<p className="sf-warning">现有目标未设置接收方限制，保持原有访问方式。添加地址并发布后生效。</p>}{(target.iec104Server.allowedClientAddresses||[]).map((address,index)=><div className="sf-allowed-row" key={index}><input aria-label={`允许连接的接收方 IP ${index+1}`} value={address} disabled={!editable} onChange={event=>{const next=[...target.iec104Server.allowedClientAddresses];next[index]=event.target.value;settings({allowedClientAddresses:next});}}/><button type="button" disabled={!editable} onClick={()=>settings({allowedClientAddresses:target.iec104Server.allowedClientAddresses.filter((_,i)=>i!==index)})}>移除</button></div>)}<button type="button" disabled={!editable||(target.iec104Server.allowedClientAddresses||[]).length>=64} onClick={()=>settings({allowedClientAddresses:[...(target.iec104Server.allowedClientAddresses||[]),'']})}>添加接收方 IP</button></div>}
      <details className="sf-form-more"><summary>连接参数与地址说明</summary><p>{target.protocol==='iec104Server'?'填写本机网卡 IP，接收方主动连接此地址；0.0.0.0 表示监听本机所有网卡。公共地址需与接收方约定一致。':'填写接收数据的设备 IP 和端口，本机主动向该地址发送 UDP 数据。'}</p><div className="sf-form-grid">{target.protocol==='udpSender'&&<>{setting('接收方端口','remotePort',1,65535)}{target.udpSender.payloadProfileId==='ev8000.point.v1'&&setting('巡视站号','stationId',0,65535)}</>}</div><label className="sf-enable"><input type="checkbox" aria-label="启用草稿目标" checked={target.enabled} disabled={!editable||!target.nodeId} onChange={event=>patch({enabled:event.target.checked})}/>启用目标（发布后生效）</label></details>
      {target.protocol==='iec104Server'&&['127.0.0.1','::1'].includes(target.iec104Server.listenAddress)&&<p className="sf-warning">当前监听本机回环地址，其他设备无法连接。</p>}{!target.enabled&&<p className="sf-warning">目标已停用，发布后不会发送。</p>}{error&&<p className="sf-error" role="alert">{error}</p>}
    </div></Dialog>}
    {remove&&<Dialog title="移除转发目标" onClose={()=>setRemove(null)} busy={locked} footer={<><button type="button" disabled={locked} onClick={()=>setRemove(null)}>取消</button><button type="button" className="eg-button danger" disabled={!editable||rcdPending} onClick={()=>{onRemove(remove.destinationId);setRemove(null);}}>确认移除</button></>}><p>移除“{remove.name}”及其转发点、地址区间？保存草稿并发布后生效。</p></Dialog>}
  </section>;
}
