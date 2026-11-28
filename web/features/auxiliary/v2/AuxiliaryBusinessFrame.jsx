import React from 'react';
import './frame.css';
// The monitoring surface owns its masthead. Keep the same content ancestors
// on every route so the shared controller and unsaved edits survive.
export function AuxiliaryBusinessFrame({children,path,context,state={},onAction,onPassword,onLogout,onSystemInfo,appearance}){
 const monitoring=path==='/ops'&&(!state.opsView||state.opsView==='screen');
 const workspaces=context.workspaces||[],has=entry=>workspaces.some(workspace=>workspace.entryPath===entry);
 return <section className={monitoring?'aux-app aux-v2-frame':undefined} data-theme={monitoring?(appearance?.theme||"tech"):undefined} data-nav-style={monitoring?(appearance?.navStyle||"segmented"):undefined} data-card-style={monitoring?(appearance?.cardStyle||"illustrated"):undefined}>
  <div className={monitoring?'aux-v2-runtime-workspace':undefined}>
   <div className={monitoring?'aux-v2-connected-runtime':undefined}>{children}</div>
  </div>
  {monitoring&&<details className="aux-v2-monitor-recovery">
   <summary className="button">恢复选项</summary>
   <nav aria-label="监控恢复入口">
    {has('/engineering')&&<button type="button" className="button" onClick={()=>onAction?.({workspace:'engineering'})}>工程配置</button>}
    {has('/diagnostics')&&<button type="button" className="button" onClick={()=>onAction?.({workspace:'diagnostics'})}>调试维护</button>}
    {onPassword&&<button type="button" className="button" onClick={onPassword}>修改密码</button>}
    {context.systemInfoReadable&&onSystemInfo&&<button type="button" className="button" onClick={onSystemInfo}>系统信息</button>}
    {onLogout&&<button type="button" className="button" onClick={onLogout}>退出登录</button>}
   </nav>
  </details>}
 </section>;
}
