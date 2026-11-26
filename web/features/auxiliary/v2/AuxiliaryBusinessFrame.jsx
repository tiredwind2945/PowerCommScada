import React,{useState} from 'react';
import {auxiliaryAsset} from '../native-assets.mjs';
import './frame.css';
// The prototype belongs to the monitoring screen only. Keep the same content
// ancestors on every route so the shared controller and unsaved edits survive.
const Icon=({name})=><img className="icon" src={auxiliaryAsset(name+'.svg')} alt="" aria-hidden="true"/>;
export function AuxiliaryBusinessFrame({children,path,context,session,state={},onAction,onPassword,onLogout,onSystemInfo,onRuntimeAction,appearance}){
 const [menu,setMenu]=useState(false);
 const monitoring=path==='/ops'&&(!state.opsView||state.opsView==='screen');
 const workspaces=context.workspaces||[],has=entry=>workspaces.some(workspace=>workspace.entryPath===entry);
 return <section className={monitoring?'aux-app aux-v2-frame':undefined} data-theme={monitoring?(appearance?.theme||"light"):undefined} data-nav-style={monitoring?(appearance?.navStyle||"angled"):undefined} data-card-style={monitoring?(appearance?.cardStyle||"summary"):undefined}>
  {monitoring&&<header className="topbar"><div className="brand"><img src={auxiliaryAsset('brand.png')} alt="PowerComm"/><div className="brand-name">PowerComm<span>SCADA · 辅控监测</span></div></div>
   <nav className="workspace" aria-label="工作区"><button className="active" disabled={!has('/ops')} onClick={()=>onAction({workspace:'ops',view:'screen'})}>运行监控</button><button disabled={!has('/engineering')} onClick={()=>onAction({workspace:'engineering'})}>工程配置</button><button disabled={!has('/diagnostics')} onClick={()=>onAction({workspace:'diagnostics'})}>调试维护</button></nav>
   <div className="top-right"><button className="button appearance-trigger" aria-label="选择界面外观" onClick={()=>onRuntimeAction?.('appearance')}><span className="appearance-swatch" aria-hidden="true"/><span>外观</span></button><button className="button" onClick={()=>onRuntimeAction?.('scenarios')}><Icon name="eye"/>运行功能</button><button className="button presentation-trigger" aria-label="全屏展示" onClick={()=>onRuntimeAction?.('enter-presentation')}><Icon name="expand"/><span>全屏</span></button><button className="top-user" aria-label="账号菜单" aria-expanded={menu} aria-controls="aux-v2-account" onClick={()=>setMenu(open=>!open)}><div className="avatar">{(session?.user?.displayName||session?.user?.username||'运').slice(0,1)}</div><span>{session?.user?.displayName||session?.user?.username||'运行用户'}</span></button>
    {menu&&<div className="aux-v2-account" id="aux-v2-account"><button onClick={()=>{setMenu(false);onPassword?.();}}>修改密码</button>{context.systemInfoReadable&&<button onClick={()=>{setMenu(false);onSystemInfo?.();}}>系统信息</button>}<button onClick={()=>{setMenu(false);onLogout?.();}}>退出登录</button></div>}
   </div>
  </header>}
  <div className={monitoring?'aux-v2-runtime-workspace':undefined}>
   <div className={monitoring?'aux-v2-connected-runtime':undefined}>{children}</div>
  </div>
 </section>;
}
