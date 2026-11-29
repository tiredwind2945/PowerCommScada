// Mount the shipped navigation for each desktop viewport and module inventory.
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
import {mountAuxiliarySurface} from '../features/auxiliary/v2/runtime.mjs';
import {auxiliaryAsset} from '../features/auxiliary/native-assets.mjs';

const expected=[
  ['环境监控','environment'],['在线监测','monitoring'],['安全防卫','security'],['火灾消防','fire'],
  ['给排水监控','water'],['灯光控制','lighting'],['应急照明',null],['智能巡视',null],
];
const all=['fire','security','monitoring','environment','lighting','water','power','general'];
const cases=[[],all.slice(0,3),all.slice(3),all];
const host=document.querySelector('#surface'),failures=[];
let layouts=0,navigationChecks=0;
const snapshot=projectAuxiliarySnapshot({directory:{projectId:'p',stations:[{stationId:'s',name:'导航回归',code:'S'}],areas:[],equipment:[]},revisionId:'r',points:[],readings:{},alarms:[]});
const check=(pass,name,modules,style)=>{if(!pass)failures.push({width:innerWidth,modules,style,name});};
try{
  for(const modules of cases){
    snapshot.sites.s.modules=modules;
    const page=mountAuxiliarySurface(host,{snapshot,asset:auxiliaryAsset,embeddedShell:true});
    for(const style of ['angled','segmented','capsule','circuit']){
      host.dataset.navStyle=style;
      layouts++;
      const footer=host.querySelector('.bottom-navigation').getBoundingClientRect();
      const nav=host.querySelector('.bottom-nav-shell'),overview=nav.querySelector('.bottom-overview').getBoundingClientRect();
      const buttons=[...nav.querySelectorAll('.bottom-module')],rects=buttons.map(button=>button.getBoundingClientRect());
      const entries=buttons.map(button=>[button.getAttribute('aria-label'),button.disabled?null:button.dataset.view]);
      check(JSON.stringify(entries)===JSON.stringify(expected),'八个固定入口顺序及启用状态与工程配置无关',modules,style);
      check(Math.abs((overview.left+overview.right)/2-innerWidth/2)<1,'总览居中',modules,style);
      check(rects.every(r=>Math.abs((r.top+r.bottom-overview.top-overview.bottom)/2)<1),'所有入口保持同一行',modules,style);
      check([overview,...rects].every(r=>r.width>0&&r.left>=footer.left-.5&&r.right<=footer.right+.5),'桌面入口保持在底栏内',modules,style);
      check(rects.every((r,i)=>!i||r.left>=rects[i-1].right-.5),'入口互不重叠',modules,style);
    }
    const select=id=>{
      host.querySelector(`.bottom-navigation [data-view="${id}"]`).click();
      navigationChecks++;
      const active=host.querySelectorAll('.bottom-navigation [aria-current="page"]');
      check(active.length===1&&active[0].dataset.view===id,'只选中当前页面',modules,'interaction');
    };
    for(const [,id] of expected)if(id)select(id);
    select('overview');
    page.destroy();
  }
}catch(error){failures.push({width:innerWidth,error:error.message});}
parent.postMessage({type:'aux-navigation-result',result:{width:innerWidth,layouts,navigationChecks,failures}},location.origin);
