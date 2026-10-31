import React from 'react';
import './forwarding-workflow.css';

export const forwardingSteps = ['目标连接', '源点与输出地址', '发送策略', '检查与保存'];

// Host adapters own drafts, validation and persistence. Navigation never saves or applies.
export function ForwardingWorkflow({step, onStepChange, locked = false, notice, children}) {
  const navigate = next => { if (!locked && next >= 0 && next < forwardingSteps.length) onStepChange(next); };
  return <section className="pc-forwarding-workflow" aria-label="转发配置流程">
    <ol className="pc-forwarding-steps" aria-label="转发配置步骤">
      {forwardingSteps.map((label, index) => <li key={label} className={step === index ? 'active' : ''}>
        <button type="button" aria-current={step === index ? 'step' : undefined} disabled={locked} onClick={() => navigate(index)}>{index + 1}. {label}</button>
      </li>)}
    </ol>
    {locked && <p role="status">{notice || '请先写入或取消当前表单，再切换转发配置步骤。'}</p>}
    <div className="pc-forwarding-step-content">{children}</div>
    <div className="pc-forwarding-step-actions">
      {step > 0 && <button type="button" disabled={locked} onClick={() => navigate(step - 1)}>上一步</button>}
      {step < forwardingSteps.length - 1 && <button type="button" disabled={locked} onClick={() => navigate(step + 1)}>下一步：{forwardingSteps[step + 1]}</button>}
    </div>
  </section>;
}
