// Vite /tests/auxiliary-navigation.html uses real iframe viewports and shared
// production CSS/runtime. No credentials, API calls or preference writes.
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
import {auxiliarySections} from '../features/auxiliary/navigation.mjs';
import {mountAuxiliaryPrototype} from '../prototypes/aux-control-review/runtime.mjs';
const fixed=auxiliarySections.map(section=>section.id);
const all=['fire','security','monitoring','environment','lighting','water','power','general'];
const cases=[...Array.from({length:9},(_,count)=>all.slice(0,count)),['fire','security','environment','lighting','water','general'],all.slice(3)];
const host=document.querySelector('#surface'),failures=[];let layouts=0,navigationChecks=0;
const snapshot=projectAuxiliarySnapshot({directory:{projectId:'p',stations:[{stationId:'s',name:'导航回归',code:'S'}],areas:[],equipment:[]},revisionId:'r',points:[],readings:{},alarms:[]});
const check=(pass,name,modules,style)=>{if(!pass)failures.push({width:innerWidth,modules,style,name});};
try{
  for(const modules of cases){
    snapshot.sites.s.modules=modules;
    const page=mountAuxiliaryPrototype(host,{snapshot,asset:name=>'/prototypes/aux-control-review/assets/'+name});
    for(const style of ['angled','segmented','capsule','circuit']){
      host.dataset.navStyle=style;layouts++;
      const footer=host.querySelector('.bottom-navigation').getBoundingClientRect(),nav=host.querySelector('.bottom-nav-shell'),overview=nav.querySelector('.bottom-overview').getBoundingClientRect();
      const buttons=[...nav.querySelectorAll('.bottom-module')],rects=buttons.map(button=>button.getBoundingClientRect());
      check(buttons.map(b=>b.dataset.view).join()===fixed.join(),'工程模块组合不改变六个固定入口及顺序',modules,style);
      check(Math.abs(nav.querySelector('.left').children.length-nav.querySelector('.right').children.length)<=1,'左右均分',modules,style);
      check(Math.abs((overview.left+overview.right)/2-innerWidth/2)<1,'总览居中',modules,style);
      check(rects.every(r=>Math.abs((r.top+r.bottom-overview.top-overview.bottom)/2)<1),'所有入口保持单行居中',modules,style);
      check([overview,...rects].every(r=>r.top>=footer.top-.5&&r.bottom<=footer.bottom+.5&&r.left>=footer.left-.5&&r.right<=footer.right+.5),'按钮完整位于底栏边界内',modules,style);
      check(buttons.every(button=>{const b=button.getBoundingClientRect(),label=button.querySelector('.bottom-item-label').getBoundingClientRect();return label.left>=b.left&&label.right<=b.right&&label.top>=b.top&&label.bottom<=b.bottom;}),'标签完整可见',modules,style);
      check(rects.every((r,i)=>!i||r.left>=rects[i-1].right),'模块不重叠',modules,style);
    }
    if(modules.length===8||modules===cases[9]){
      for(const module of fixed){
        host.querySelector(`.bottom-navigation [data-view="${module}"]`).click();navigationChecks++;
        check(host.querySelector('.bottom-module[aria-current="page"]')?.dataset.view===module,'入口可进入对应模块',modules,'interaction');
      }
      host.querySelector('.bottom-overview').click();navigationChecks++;
      check(host.querySelector('.bottom-overview')?.getAttribute('aria-current')==='page','可返回总览',modules,'interaction');
    }
    page.destroy();
  }
}catch(error){failures.push({width:innerWidth,error:error.message});}
parent.postMessage({type:'aux-navigation-result',result:{width:innerWidth,layouts,navigationChecks,failures}},location.origin);
