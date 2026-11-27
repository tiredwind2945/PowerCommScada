import React from 'react';
import './auxiliary-build-path.css';

const steps=['设置本站','导入点表','确认识别设备','导入图纸并核对','检查启用'];

export function AuxiliaryBuildPath({step,onStep,canOpen=()=>false,children,action,secondaryAction}) {
  return <nav className="aux-build-path" aria-label="辅控建站进度">
    <ol>
      {steps.map((label,index)=>{
        const number=index+1,active=number===step;
        const content=<><span className="aux-build-path__number" aria-hidden="true">{number}</span>{label}</>;
        return <li key={label} aria-current={active?'step':undefined}>
          {!active&&canOpen(number)?<button type="button" onClick={()=>onStep(number)}>{content}</button>:<span>{content}</span>}
        </li>;
      })}
    </ol>
    {(children||action)&&<div className="aux-build-path__next">{children&&<p>{children}</p>}
      {action&&<div className="aux-build-path__actions">{secondaryAction}{action}</div>}
    </div>}
  </nav>;
}
