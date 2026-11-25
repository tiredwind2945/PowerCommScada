import React,{useState} from 'react';
import {auxiliaryAsset} from '../native-assets.mjs';
import './frame.css';
// The header and workbench structure are copied from v2's renderHeader/sidebar.
// The controller supplies the existing authorized navigation and edit locks.
const groups=[
 ['工程设置',[['setup','工程资料与采集','gear'],['equipment','站点与设备','devices'],['placement','设备位置','pin'],['screens','监控画面','grid']]],
 ['业务策略',[['alarms','告警配置','alarm'],['control','联动与控制','layers'],['lighting','照明场景','lighting'],['forwarding','转发配置','arrow']]],
 ['工程管理',[['overview','已发布配置','eye'],['publication','检查与发布','check'],['users','用户与权限','user']]],
];
const Icon=({name})=><img className="icon" src={auxiliaryAsset(name+'.svg')} alt="" aria-hidden="true"/>;
export function AuxiliaryBusinessFrame({children,path,context,session,state={},onAction,onPassword,onLogout,onSystemInfo,onRuntimeAction,appearance}){
 const [menu,setMenu]=useState(false);
 const engineering=path==='/engineering',diagnostics=path==='/diagnostics',systemInfo=path==='/system-info';
 const workspaces=context.workspaces||[],has=entry=>workspaces.some(workspace=>workspace.entryPath===entry);
 const navigation=state.navigation||{},navigationId=id=>id==='lighting'?'control':id,selected=id=>state.engineeringView===navigationId(id)&&(id!=='control'&&id!=='lighting'||(state.controlSection==='lighting'?id==='lighting':id==='control')),select=id=>{onAction({workspace:'engineering',view:navigationId(id),controlSection:id==='lighting'?'lighting':'actions'});setMenu(false);};
 return <section className="aux-app aux-v2-frame" data-theme={appearance?.theme||"light"} data-nav-style={appearance?.navStyle||"angled"} data-card-style={appearance?.cardStyle||"summary"} data-workbench={String(engineering)}>
  <header className="topbar"><div className="brand"><img src={auxiliaryAsset('brand.png')} alt="PowerComm"/><div className="brand-name">PowerComm<span>SCADA · 辅控监测</span></div></div>
   <nav className="workspace" aria-label="工作区"><button className={!engineering&&!diagnostics&&!systemInfo?'active':''} disabled={!has('/ops')} onClick={()=>onAction({workspace:'ops',view:'screen'})}>运行监控</button><button className={engineering?'active':''} disabled={!has('/engineering')} onClick={()=>onAction({workspace:'engineering'})}>工程配置</button><button className={diagnostics?'active':''} disabled={!has('/diagnostics')} onClick={()=>onAction({workspace:'diagnostics'})}>调试维护</button></nav>
   <div className="top-right">{path==='/ops'&&(!state.opsView||state.opsView==='screen')&&<><button className="button appearance-trigger" aria-label="选择界面外观" onClick={()=>onRuntimeAction?.('appearance')}><span className="appearance-swatch" aria-hidden="true"/><span>外观</span></button><button className="button" onClick={()=>onRuntimeAction?.('scenarios')}><Icon name="eye"/>运行功能</button><button className="button presentation-trigger" aria-label="全屏展示" onClick={()=>onRuntimeAction?.('enter-presentation')}><Icon name="expand"/><span>全屏</span></button></>}<button className="top-user" aria-label="账号菜单" aria-expanded={menu} aria-controls="aux-v2-account" onClick={()=>setMenu(open=>!open)}><div className="avatar">{(session?.user?.displayName||session?.user?.username||'运').slice(0,1)}</div><span>{session?.user?.displayName||session?.user?.username||'运行用户'}</span></button>
    {menu&&<div className="aux-v2-account" id="aux-v2-account"><button onClick={()=>{setMenu(false);onPassword?.();}}>修改密码</button>{context.systemInfoReadable&&<button onClick={()=>{setMenu(false);onSystemInfo?.();}}>系统信息</button>}<button onClick={()=>{setMenu(false);onLogout?.();}}>退出登录</button></div>}
   </div>
  </header>
  <div className={engineering?'review-workspace':'aux-v2-runtime-workspace'}>
   {engineering&&<aside className="cfg-sidebar"><div className="cfg-project"><Icon name="building"/><div><strong>辅控工程</strong><small>{state.pending?'有未完成编辑或待核查任务':'工程配置'}</small></div></div><nav aria-label="工程配置导航">{groups.map(([label,items])=><div className="cfg-nav-group" key={label}><p>{label}</p>{items.filter(([id])=>!navigation[navigationId(id)]?.hidden).map(([id,label,icon])=><button key={id} className={selected(id)?'active':''} aria-current={selected(id)?'page':undefined} disabled={!navigation[navigationId(id)]||navigation[navigationId(id)].disabled} onClick={()=>select(id)}><Icon name={icon}/>{label}</button>)}</div>)}</nav><div className="cfg-sidebar-bottom"><button className="button" disabled={!has('/ops')} onClick={()=>onAction({workspace:'ops',view:'screen'})}><Icon name="arrow"/>返回运行画面</button></div></aside>}
   <div className={engineering?'cfg-main aux-v2-connected-main':'aux-v2-connected-runtime'}>{children}</div>
  </div>
 </section>;
}
