// Actual login shell and shared scroll surfaces; API responses remain in memory.
import React,{useEffect,useRef,useState} from 'react';
import {createRoot} from 'react-dom/client';
import {createPortal} from 'react-dom';
import AppShell from '../app/AppShell.jsx';
import '../workspaces/engineering/auxiliary-equipment-workspace.css';
import surfaceStyles from '../features/auxiliary/v2/live-surface.css?url';
const params=new URLSearchParams(location.search),business=params.get('business')||'auxiliary',calls=[];
const nativeFetch=window.fetch;
const json=(value,status=200)=>new Response(JSON.stringify(value),{status,headers:{'Content-Type':'application/json'}});
window.fetch=async(url,options={})=>{
 const path=new URL(url,location.origin).pathname;if(!path.startsWith('/api/'))return nativeFetch(url,options);
 calls.push({path,method:options.method||'GET'});const output=document.querySelector('output');if(output)output.textContent=JSON.stringify(calls);
 if(path==='/api/v1/web/host')return json({schemaVersion:'1',webContractVersion:'1',hostKind:'scada',authKind:'sessionCookie'});
 if(path==='/api/v1/web/business')return json({schemaVersion:'1',state:'fixed',business,writable:false});
 if(path==='/api/v1/auth/login')return json({message:'隔离登录示例：用户名或密码不正确。'},401);
 return json({},401);
};
const virtualLocation={pathname:'/login',reload:()=>location.reload()};
const browser={document,location:virtualLocation,history:{replaceState:(_s,_t,path)=>{virtualLocation.pathname=path;},pushState:(_s,_t,path)=>{virtualLocation.pathname=path;}},addEventListener:window.addEventListener.bind(window),removeEventListener:window.removeEventListener.bind(window),setInterval:window.setInterval.bind(window),clearInterval:window.clearInterval.bind(window),setTimeout:window.setTimeout.bind(window),clearTimeout:window.clearTimeout.bind(window)};
const registry={hostKind:'scada',webContractVersion:'1',authKind:'sessionCookie',Workspace:()=>null,modules:['configuration'],documentRoutes:['/','/login','/workspaces','/password','/engineering'],workspacePaths:['/engineering']};
function ShadowScroll(){
 const ref=useRef(null),[target,setTarget]=useState(null);
 useEffect(()=>{const shadow=ref.current.attachShadow({mode:'open'}),link=document.createElement('link'),host=document.createElement('section');link.rel='stylesheet';link.href=surfaceStyles;host.className='aux-app aux-native';host.dataset.theme='tech';host.style.height='240px';host.style.overflow='auto';host.tabIndex=0;host.setAttribute('aria-label','监控画面滚动区域');shadow.append(link,host);setTarget(host);return()=>{shadow.replaceChildren();};},[]);
 return <div ref={ref} className="shadow-scroll-demo">{target&&createPortal(<div className="panel">{Array.from({length:18},(_,i)=><p key={i} style={{padding:'10px 14px'}}>监控设备 {i+1}</p>)}</div>,target)}</div>;
}
function ScrollExamples(){return <div className="pc-app-shell host-scada" data-business={business} style={{padding:24}}>
 <h1 style={{fontSize:20}}>滚动条 · 实际共享样式核验</h1>
 <div style={{display:'grid',gridTemplateColumns:'210px minmax(0,1fr)',gap:18}}>
  <aside className="pc-app-navigation" style={{height:520}}><h2>后台导航</h2><div className="pc-navigation-scroll" tabIndex={0} aria-label="导航滚动区域">{Array.from({length:28},(_,i)=><p key={i} style={{padding:'10px'}}>工程入口 {i+1}</p>)}</div></aside>
  <main style={{minWidth:0}}><section className="ae-workspace" style={{height:520}}><h2>设备配置</h2><div className="ae-config" tabIndex={0} aria-label="设备资料滚动区域" style={{height:430}}>{Array.from({length:24},(_,i)=><p key={i} style={{padding:'16px 0',borderBottom:'1px solid var(--pc-border)'}}>设备属性 / 关联测点 {i+1}</p>)}<div className="ae-table" tabIndex={0} aria-label="横向滚动表格"><table style={{minWidth:1400}}><tbody><tr>{Array.from({length:10},(_,i)=><td key={i}>测点列 {i+1}</td>)}</tr></tbody></table></div></div></section></main>
 </div><h2>监控画面</h2><ShadowScroll/><div style={{height:140}}/></div>;}
createRoot(document.getElementById('root')).render(<><output hidden/>{params.has('scroll')?<ScrollExamples/>:<AppShell registry={registry} browser={browser}/>}</>);
