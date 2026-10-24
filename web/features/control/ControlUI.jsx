import React,{useEffect,useId,useRef} from 'react';
import './control.css';

export function UnknownCommand({commandId,busy,onVerify}) {
  return <div className="pc-control-unknown" role="status"><strong>操作受理结果待查证</strong><p>请查询原命令。网络超时不代表设备没有动作，核验前不能申请另一条命令。</p><code>{commandId}</code><button type="button" disabled={busy} onClick={onVerify}>查询原命令</button></div>;
}

export function ControlConfirmation({title,children,busy,onClose,onConfirm,confirmLabel='确认申请'}) {
  const titleId=useId(),dialog=useRef(null);
  useEffect(()=>{const previous=globalThis.document?.activeElement;dialog.current?.querySelector('button:not(:disabled)')?.focus();return()=>{if(previous?.isConnected)previous.focus();};},[]);
  function keyboard(event){if(event.key==='Escape' && !busy){event.preventDefault();onClose();}if(event.key==='Tab'){const focusable=[...dialog.current.querySelectorAll('button:not(:disabled),input:not(:disabled),select:not(:disabled),textarea:not(:disabled),[tabindex="0"]')];if(!focusable.length){event.preventDefault();return;}const first=focusable[0],last=focusable.at(-1);if(event.shiftKey && globalThis.document.activeElement===first){event.preventDefault();last.focus();}else if(!event.shiftKey && globalThis.document.activeElement===last){event.preventDefault();first.focus();}}}
  return <div className="pc-control-modal-backdrop" onClick={event=>{if(event.target===event.currentTarget && !busy)onClose();}}><section ref={dialog} className="pc-control-modal" role="dialog" aria-modal="true" aria-labelledby={titleId} onKeyDown={keyboard}><h3 id={titleId}>{title}</h3>{children}<div className="pc-control-actions"><button type="button" disabled={busy} onClick={onClose}>返回核对</button><button type="button" className="pc-control-primary" disabled={busy} onClick={onConfirm}>{busy?'正在提交…':confirmLabel}</button></div></section></div>;
}

export function ControlNotice({enabled,preview,simulationOnly=true}) {
  if(preview)return <div className="pc-control-notice" data-tone="warning">页面预览。控制申请、审批与取消均已禁用。</div>;
  return <div className="pc-control-notice" data-tone={enabled?'warning':undefined}><strong>{enabled?(simulationOnly?'模拟设备控制验证':'隔离环境协议控制验证'):'设备控制默认关闭'}</strong><p>{enabled?'本轮仅用于隔离模拟装置验证。受理、发送、协议回执与独立反馈分别显示；反馈匹配仅表示点状态满足预期。审批后仍由服务端重新授权。':'服务端尚未启用控制能力。可以核对已发布目标与历史命令，申请与审批保持关闭。'}</p></div>;
}
