import React from 'react';
import {ArrowRight} from '@phosphor-icons/react';
import './auxiliary-build-path.css';

const steps=['设置本站','导入点表','配置设备','导入图纸','检查并启用'];

export function AuxiliaryBuildPath({step,onStep,canOpen=()=>false,children,action,secondaryAction,enableAction}) {
  return <nav className="aux-build-path" aria-label="辅控建站进度">
    <div className="aux-build-path__row">
      <ol>
        {steps.map((label,index)=>{
          const number=index+1,active=number===step;
          const content=<><span className="aux-build-path__number" aria-hidden="true">{number}</span>{label}</>;
          return <li key={label} data-progress={active?'current':number<step?'past':'upcoming'} aria-current={active?'step':undefined}>
            {enableAction&&number===steps.length?<button type="button" className="aux-build-path__enable" disabled={enableAction.disabled}
              onClick={enableAction.onClick}>{content}<ArrowRight size={17} aria-hidden="true"/></button>
              :!active&&canOpen(number)?<button type="button" onClick={()=>onStep(number)}>{content}</button>:<span>{content}</span>}
          </li>;
        })}
      </ol>
      {(children||action)&&<div className="aux-build-path__next">{children&&<div className="aux-build-path__summary">{children}</div>}
        {action&&<div className="aux-build-path__actions">{secondaryAction}{action}</div>}
      </div>}
    </div>
  </nav>;
}
