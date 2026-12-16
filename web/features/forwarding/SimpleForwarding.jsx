import React, {useEffect, useId, useMemo, useRef, useState} from 'react';
import {ArrowsLeftRight,ListChecks,Plus} from '@phosphor-icons/react';
import {createDestination, protocolLabels, validateConfiguration, literalIp, validAllowedClientAddresses} from './model.mjs';
import {ForwardingUnknownSave} from './ForwardingUI.jsx';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {IpAddressInput} from '../../shared/ui/IpAddressInput.jsx';
import './simple-forwarding.css';
import '../../shared/ui/point-tree.css';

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
export function SimpleForwarding({context, page, configuration, nodes, sourceReady, editable, busy, conflict, unknown, rcdPending, accessBlocked, dirty, runtimeTarget, controlSaveRef, selectionView=false, selectedId='', pointKind='signal', onView, onSelect, onLoad, onSources, onApply, applyDisabled, onCancel, cancelDisabled, onSelectPoints, onExport, onVerify, onCopy, onDiscardBlocked, onRemove, onAdvanced, onCommitTarget, onEditorPending, editorPending=false, editorReset, baseline='', children}) {
  const [editor,setEditor]=useState(null),[error,setError]=useState(''),[remove,setRemove]=useState(null);
  const [receiverError,setReceiverError]=useState(false),[invalidReceiverIndex,setInvalidReceiverIndex]=useState(null),[advancedOpen,setAdvancedOpen]=useState(false);
  const receiverErrorId=useId(),receiverRefs=useRef(new Map()),addReceiverRef=useRef(null);
  useEffect(()=>{setEditor(null);setError('');setRemove(null);},[editorReset]);
  useEffect(()=>{onEditorPending?.(!!editor);return()=>onEditorPending?.(false);},[!!editor,onEditorPending]);
  const locked=busy||!!unknown||rcdPending||accessBlocked;
  const navigationLocked=locked||(selectionView&&editorPending);
  const close=()=>{setEditor(null);setError('');setReceiverError(false);setAdvancedOpen(false);};
  const open=(target)=>{setEditor({creating:!target,value:target?structuredClone(target):quickDestination('iec104Server',nodes,configuration.destinations)});setError('');setReceiverError(false);setAdvancedOpen(false);};
  // Only explicit draft operations prepare a revision. Resume once, after
  // the host has mounted the matching draft and verified its source nodes.
  function begin(action,item){
    if(context.browseForwarding){
      if(action==='points'){
        if(item)onSelectPoints(item.destinationId);
        else onView?.(true);
      }else if(action==='start'){
        context.onForwardingEdit?.({action:selectionView?'points':'start',id:item?.destinationId,kind:pointKind});
      }
      return;
    }
    if(action==='start'){if(item)onSelectPoints(item.destinationId);return;}
    if(action==='edit')open(item||null);
    if(action==='remove')setRemove(item);
    if(action==='points')item?onSelectPoints(item.destinationId):onView?.(true);
    if(action==='advanced')onAdvanced?.();
    if(action==='export')onExport?.(item);
  }
  useEffect(()=>{
    if(!editable||!sourceReady||!configuration||context.browseForwarding)return;
    const intent=context.takeForwardingIntent?.();
    if(!intent)return;
    const item=configuration.destinations.find(d=>d.destinationId===intent.id);
    if(intent.action==='points'){
      if(item)onSelectPoints(item.destinationId,intent.kind);
      else onView?.(true,intent.kind);
    }else if(!intent.id||item)begin(intent.action,item);
  },[editable,sourceReady,configuration,context.takeForwardingIntent]);
  const target=editor?.value;
  const patch=values=>{setEditor(current=>({...current,value:{...current.value,...values}}));setError('');setReceiverError(false);};
  const settings=values=>patch({[target.protocol]:{...target[target.protocol],...values}});
  const addReceiverButton=()=> <button ref={addReceiverRef} type="button" disabled={!editable||(target.iec104Server.allowedClientAddresses||[]).length>=64} onClick={()=>settings({allowedClientAddresses:[...(target.iec104Server.allowedClientAddresses||[]),'']})}>添加接收方 IP</button>;
  const setting=(label,key,min,max)=><label>{label}<input aria-label={label} type="number" min={min} max={max} value={target[target.protocol][key]} disabled={!editable} onChange={event=>settings({[key]:event.target.value===''?'':Number(event.target.value)})}/></label>;
  function apply(){
    if(!editable)return;
    const candidate={...target,name:target.name.trim()};
    const destinations=editor.creating?[...configuration.destinations,candidate]:configuration.destinations.map(item=>item.destinationId===candidate.destinationId?candidate:item);
    const issues=validateConfiguration({schemaVersion:2,projectId:configuration.projectId,destinations,mappings:[],iec104Ranges:[]});
    if(!candidate.nodeId||!nodes.includes(candidate.nodeId)){setError('请选择已核验的执行节点。');return;}
    if(!literalIp(candidate[candidate.protocol][candidate.protocol==='udpSender'?'remoteAddress':'listenAddress'])){if(candidate.protocol==='iec104Server')setAdvancedOpen(true);setError('请填写有效的 IPv4 或 IPv6 地址。');return;}
    if(candidate.protocol==='iec104Server'&&(editor.creating||Object.hasOwn(candidate.iec104Server,'allowedClientAddresses'))&&!validAllowedClientAddresses(candidate.iec104Server.allowedClientAddresses)){const addresses=candidate.iec104Server.allowedClientAddresses||[];const index=addresses.findIndex((_,i)=>!validAllowedClientAddresses(addresses.slice(0,i+1)));setInvalidReceiverIndex(index);setReceiverError(true);setError('请填写有效且不重复的接收方 IP。');(receiverRefs.current.get(index)||addReceiverRef.current)?.focus();return;}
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
  return <section className="sf-page sf-page--central sf-page--workspace pc-module-page" aria-label="转发配置">
    <div className="sf-workspace-bar pc-module-header pc-module-header--sticky"><nav className="pc-tabs sf-workspace-tabs" aria-label="转发配置内容">
      <button type="button" className="pc-tab" aria-current={!selectionView?'page':undefined} disabled={navigationLocked} onClick={()=>onView?.(false)}><ArrowsLeftRight aria-hidden="true"/>转发配置</button>
      <button type="button" className="pc-tab" aria-current={selectionView?'page':undefined} disabled={navigationLocked} onClick={()=>begin('points')}><ListChecks aria-hidden="true"/>转发点维护</button>
    </nav><div className="sf-actions">{context.browseForwarding&&(context.activeRevisionId||context.localForward)&&<span className="ps-tag" role="status">已发布 · 只读</span>}{!context.browseForwarding&&onAdvanced&&<details className="sf-more"><summary aria-label="更多转发配置">更多</summary><button type="button" disabled={navigationLocked} onClick={()=>begin('advanced')}>详细转发配置</button></details>}<button type="button" disabled={navigationLocked||dirty&&!conflict||!context.revisionId&&!context.browseForwarding} onClick={onLoad}>{conflict&&dirty?'放弃修改并重新读取':'刷新'}</button>{!context.browseForwarding&&configuration&&!selectionView&&<button type="button" className="sf-primary" disabled={!editable||rcdPending||configuration.destinations.length>=100||!sourceReady} onClick={()=>begin('edit')}><Plus size={16} aria-hidden="true"/>添加转发目标</button>}{!context.browseForwarding&&onCancel&&<button type="button" disabled={cancelDisabled} onClick={onCancel}>取消修改</button>}{context.browseForwarding?<button type="button" className="sf-primary" disabled={navigationLocked||!editable||!context.onForwardingEdit} onClick={()=>begin('start',selectionView?configuration?.destinations.find(item=>item.destinationId===selectedId):undefined)}>开始编辑</button>:controlSaveRef?<span ref={controlSaveRef}/>:<button className="sf-primary" type="button" disabled={applyDisabled} onClick={onApply}>保存并生效</button>}</div></div>
    <div className="sf-workspace-body pc-module-body">
      <div className="sf-workspace-notices">
        {runtimeTarget&&<button type="button" disabled={locked||dirty} onClick={context.onReturnRuntime}>返回运行排障</button>}
        {unknown&&(context.localForward?<button type="button" disabled={busy} onClick={onVerify}>读取当前配置</button>:<ForwardingUnknownSave operationId={unknown.operationId} busy={busy} onVerify={onVerify} onCopy={onCopy}/>)}
        {accessBlocked&&<button type="button" disabled={busy} onClick={onDiscardBlocked}>放弃受限的本地未保存配置</button>}
        {configuration&&!selectionView&&!sourceReady&&!busy&&!conflict&&<button type="button" disabled={!!unknown||rcdPending} onClick={onSources}>重新读取采集点</button>}
      </div>
      {!configuration&&!busy&&<div className="sf-empty">转发配置未读取。<button type="button" disabled={locked||conflict} onClick={onLoad}>重新读取</button></div>}
      {configuration&&(selectionView?<div className="sf-point-layout"><aside className="pc-point-tree" aria-label="转发目标"><div className="pc-point-tree__heading"><strong>转发目标</strong><span>{configuration.destinations.length}</span></div><nav className="pc-point-tree__list" aria-label="选择转发目标">{configuration.destinations.map(item=><button className="pc-point-tree__item" type="button" key={item.destinationId} title={item.name} aria-pressed={selectedId===item.destinationId} disabled={navigationLocked} onClick={()=>onSelect(item.destinationId)}>{item.name}</button>)}{!context.browseForwarding&&!configuration.destinations.length&&<button type="button" className="sf-primary" disabled={!editable||!sourceReady} onClick={()=>begin('edit')}><Plus size={16}/>添加转发目标</button>}</nav></aside><div className="sf-point-content">{children}</div></div>:<div className="sf-region">
        {configuration.destinations.length?<div className="sf-target-table-wrap"><table className="sf-target-table"><thead><tr><th>目标名称</th><th>转发协议</th><th>连接地址</th><th>转发点数</th><th>配置状态</th><th>操作</th></tr></thead><tbody>{configuration.destinations.map(item=>{const address=item.protocol==='udpSender'?`${item.udpSender.remoteAddress}:${item.udpSender.remotePort}`:`${item[item.protocol].listenAddress}:${item[item.protocol].port}`;const count=targetRows.get(item.destinationId).count+(page?.partial?(page.mappingCounts?.[item.destinationId]||0):0);const normal=['iec104Server','udpSender'].includes(item.protocol);return <tr key={item.destinationId}><td>{context.browseForwarding?<strong>{item.name}</strong>:<button type="button" className="sf-name-link" disabled={locked||!normal} onClick={()=>begin('edit',item)}>{item.name}</button>}{nodes.length>1&&<small>{item.nodeId||'待分配节点'}</small>}</td><td>{item.protocol==='iec104Server'?'IEC 104':item.protocol==='udpSender'?'UDP':protocolLabels[item.protocol]}</td><td><span className="sf-target-address" title={address}>{address}</span>{item.protocol==='iec104Server'&&<small className="sf-target-address-meta" title={`公共地址 ${item.iec104Server.commonAddress} · ${item.iec104Server.allowedClientAddresses?.length?`允许接收方 ${item.iec104Server.allowedClientAddresses.join('、')}`:'未设置接收方限制'}`}>公共地址 {item.iec104Server.commonAddress} · {item.iec104Server.allowedClientAddresses?.length?`允许接收方 ${item.iec104Server.allowedClientAddresses.join('、')}`:'未设置接收方限制'}</small>}</td><td><button className="sf-name-link" type="button" disabled={locked||!normal} aria-label={`维护${item.name}的转发点`} onClick={()=>begin('points',item)}>{count} 点</button></td><td><span className="sf-target-status">{context.browseForwarding?'已发布':targetRows.get(item.destinationId).saved?'已保存':'待保存'}</span><small>{context.localForward?(item.enabled?'已启用':'已停用'):(context.browseForwarding?(item.enabled?'配置启用':'配置停用'):(item.enabled?'草稿启用':'草稿停用'))}</small></td><td><div className="sf-row-actions">{!context.browseForwarding&&<button type="button" disabled={!editable||rcdPending||!normal} onClick={()=>begin('edit',item)} aria-label={`编辑${item.name}`}>编辑</button>}<button type="button" disabled={locked} onClick={()=>begin('points',item)}>维护点位</button>{!context.browseForwarding&&<><button type="button" disabled={!editable||rcdPending} onClick={()=>begin('remove',item)} aria-label={`移除${item.name}`}>移除</button>{onExport&&<button type="button" disabled={locked||dirty||conflict||editorPending||!page} aria-label={`导出${item.name}转发点表`} title={dirty?(context.localForward?'请先保存并生效':'请先保存转发草稿'):(context.localForward?'导出已保存的转发点表':'导出已保存的转发草稿点表')} onClick={()=>begin('export',item)}>导出点表</button>}</>}</div></td></tr>;})}</tbody></table></div>:<div className="sf-empty sf-empty--targets"><strong>还没有转发目标</strong></div>}
      </div>)}
    </div>
    {editor&&configuration&&<Dialog className="sf-target-dialog" title={editor.creating?'添加转发目标':'编辑转发目标'} onClose={close} busy={locked} footer={<><button type="button" disabled={locked} onClick={close}>取消</button><button type="button" className="eg-button primary" disabled={!editable||rcdPending} onClick={apply}>{editor.creating?'下一步：选择采集点':'确定'}</button></>}><div className="sf-target-form" onKeyDown={event=>{if(event.key==='Enter'&&event.target.tagName==='INPUT'&&!event.nativeEvent.isComposing){event.preventDefault();apply();}}}>
      <div className="sf-form-grid"><label className="sf-form-name">目标名称<input aria-label="目标名称" maxLength={128} value={target.name} disabled={!editable} onChange={event=>patch({name:event.target.value})}/></label><label>转发协议<select aria-label="转发协议" value={target.protocol} disabled={!editable||!editor.creating} onChange={event=>{const fresh=quickDestination(event.target.value,nodes,configuration.destinations);setEditor(current=>({...current,value:{...fresh,destinationId:current.value.destinationId,name:current.value.name,nodeId:current.value.nodeId}}));setError('');setReceiverError(false);}}><option value="iec104Server">IEC 104</option><option value="udpSender">UDP</option></select></label>
      {target.protocol==='iec104Server'?setting('监听端口','port',1,65535):setting('接收方端口','remotePort',1,65535)}
      {target.protocol==='udpSender'&&<><label className="sf-form-address">接收方 IP<IpAddressInput aria-label="接收方 IP" value={target.udpSender.remoteAddress} disabled={!editable} onChange={value=>settings({remoteAddress:value})}/></label>{target.udpSender.payloadProfileId==='ev8000.point.v1'&&setting('巡视站号','stationId',0,65535)}</>}
      {nodes.length!==1&&<label>执行节点<select aria-label="执行节点" value={target.nodeId} disabled={!editable||(!editor.creating&&configuration.mappings.some(mapping=>mapping.destinationId===target.destinationId))||configuration.iec104Ranges.some(range=>range.destinationId===target.destinationId)} onChange={event=>patch({nodeId:event.target.value,enabled:!!event.target.value})}><option value="">请选择节点</option>{target.nodeId&&!nodes.includes(target.nodeId)&&<option value={target.nodeId}>{target.nodeId}（来源尚未核验）</option>}{nodes.map(node=><option key={node} value={node}>{node}</option>)}</select></label>}</div>
      {target.protocol==='iec104Server'&&<div className="sf-allowed-clients"><strong>允许连接的接收方 IP {Object.hasOwn(target.iec104Server,'allowedClientAddresses')&&<span aria-hidden="true">（必填）</span>}</strong>{!Object.hasOwn(target.iec104Server,'allowedClientAddresses')&&<p className="sf-warning">现有目标未设置接收方限制，保持原有访问方式。添加地址并{context.localForward?'保存':'发布'}后生效。</p>}{(target.iec104Server.allowedClientAddresses||[]).map((address,index)=><div className="sf-allowed-row" key={index}><input ref={element=>{if(element)receiverRefs.current.set(index,element);else receiverRefs.current.delete(index);}} aria-label={`允许连接的接收方 IP ${index+1}`} required aria-invalid={receiverError&&invalidReceiverIndex===index?true:undefined} aria-describedby={receiverError&&invalidReceiverIndex===index?receiverErrorId:undefined} value={address} disabled={!editable} onChange={event=>{const next=[...target.iec104Server.allowedClientAddresses];next[index]=event.target.value;settings({allowedClientAddresses:next});}}/><button type="button" disabled={!editable} onClick={()=>settings({allowedClientAddresses:target.iec104Server.allowedClientAddresses.filter((_,i)=>i!==index)})}>移除</button>{index===target.iec104Server.allowedClientAddresses.length-1&&addReceiverButton()}</div>)}{!(target.iec104Server.allowedClientAddresses||[]).length&&addReceiverButton()}{receiverError&&<p id={receiverErrorId} className="sf-error sf-field-error" role="alert">{error}</p>}</div>}
      <details className="sf-form-more" open={advancedOpen} onToggle={event=>setAdvancedOpen(event.currentTarget.open)}><summary>高级设置</summary>{target.protocol==='iec104Server'&&<div className="sf-form-grid"><label>本机监听 IP<IpAddressInput aria-label="本机监听 IP" value={target.iec104Server.listenAddress} disabled={!editable} onChange={value=>settings({listenAddress:value})}/></label>{setting('公共地址 CA','commonAddress',1,65535)}</div>}<label className="sf-enable"><input type="checkbox" aria-label={context.localForward?'启用目标':'启用草稿目标'} checked={target.enabled} disabled={!editable||!target.nodeId} onChange={event=>patch({enabled:event.target.checked})}/>启用目标</label></details>
      {target.protocol==='iec104Server'&&['127.0.0.1','::1'].includes(target.iec104Server.listenAddress)&&<p className="sf-warning">当前监听本机回环地址，其他设备无法连接。</p>}{!target.enabled&&<p className="sf-warning">目标已停用，{context.localForward?'保存':'发布'}后不会发送。</p>}{error&&!receiverError&&<p className="sf-error" role="alert">{error}</p>}
    </div></Dialog>}
    {remove&&<Dialog title="移除转发目标" onClose={()=>setRemove(null)} busy={locked} footer={<><button type="button" disabled={locked} onClick={()=>setRemove(null)}>取消</button><button type="button" className="eg-button danger" disabled={!editable||rcdPending} onClick={()=>{onRemove(remove.destinationId);setRemove(null);}}>确认移除</button></>}><p>移除“{remove.name}”及其转发点、地址区间？点击“保存并生效”后应用。</p></Dialog>}
  </section>;
}
