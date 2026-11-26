// Isolated style contract: no server, saved project, session or equipment action.
import React from 'react';
import {createRoot} from 'react-dom/client';
import '../app/AppShell.jsx';
import '../workspaces/engineering/project-setup.css';
import '../features/data/central-prototype.css';
import '../features/data/data.css';
import '../features/forwarding/simple-forwarding.css';
import '../features/identity/identity.css';
function Sample({business}){return <section className="pc-app-shell" data-business={business} style={{padding:16}}><h2>{business}</h2><div className="pc-data-app pc-central-realtime"><div className="ps-card">配置卡片</div><div className="sf-page"><button className="sf-primary">主要操作</button><input className="pc-control" aria-label={business+'输入'} value="已配置" readOnly/></div><div className="oc-realtime-overview"><div className="oc-list-head"><div className="oc-filters"><div className="pc-data-type-tabs pc-tabs" role="tablist" aria-label={business+'点位类型'}><button className="pc-tab" role="tab" aria-selected="true">全部</button><button className="pc-tab" role="tab" aria-selected="false">遥测</button></div></div><form className="oc-realtime-search"><label className="oc-search"><span aria-hidden="true">⌕</span><input type="search" aria-label={business+'搜索点名'} placeholder="搜索点名"/></label></form></div></div><span className="pc-data-quality" data-tone="good">良好</span><span className="pc-data-quality" data-tone="bad">错误</span></div></section>}
function verify(){const checks=[];const get=(b,s)=>getComputedStyle(document.querySelector(`[data-business=${b}] ${s}`));const check=(name,pass)=>checks.push({name,pass});
 for(const b of ['forward','central']){check(b+'仍为原白底',get(b,'.ps-card').backgroundColor==='rgb(255, 255, 255)');check(b+'保持浅色原生控件',get(b,'.pc-data-app').colorScheme==='light');}
 for(const b of ['forward','central']){check(b+'页签底板保持浅色',get(b,'.pc-tabs').backgroundColor==='rgb(246, 248, 252)');check(b+'搜索框保持浅色',get(b,'.oc-search').backgroundColor==='rgb(246, 248, 252)');}
 check('辅控页签底板继承科技蓝',get('auxiliary','.pc-tabs').backgroundColor==='rgb(10, 50, 100)');
 check('辅控搜索框继承科技蓝',get('auxiliary','.oc-search').backgroundColor==='rgb(10, 50, 100)');
 check('辅控选中页签使用青蓝底色与描边',get('auxiliary','.pc-tab[aria-selected=true]').backgroundColor==='rgb(6, 74, 125)'&&get('auxiliary','.pc-tab[aria-selected=true]').borderColor==='rgb(83, 216, 255)');
 check('辅控未选中页签文字可读',get('auxiliary','.pc-tab[aria-selected=false]').color==='rgb(170, 203, 232)');
 check('辅控卡片使用科技蓝',get('auxiliary','.ps-card').backgroundColor==='rgb(7, 43, 89)');
 check('辅控输入使用科技蓝',get('auxiliary','input').backgroundColor==='rgb(10, 50, 100)');
 check('辅控原生控件使用深色',get('auxiliary','.pc-data-app').colorScheme==='dark');
 check('辅控主操作白字蓝底',get('auxiliary','.sf-primary').color==='rgb(255, 255, 255)'&&get('auxiliary','.sf-primary').backgroundColor==='rgb(8, 117, 179)');
 check('正常状态保持绿色',get('auxiliary','[data-tone=good]').color==='rgb(85, 217, 189)');
 check('错误状态保持红色',get('auxiliary','[data-tone=bad]').color==='rgb(255, 142, 158)');
 document.querySelector('pre').textContent=JSON.stringify({passed:checks.every(c=>c.pass),checks},null,2);
}
createRoot(document.getElementById('root')).render(<><button id="verify-theme" onClick={verify}>核验主题隔离</button><pre aria-live="polite"/>{['auxiliary','forward','central'].map(b=><Sample key={b} business={b}/>)}</>);
