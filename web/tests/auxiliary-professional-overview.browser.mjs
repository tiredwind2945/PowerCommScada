import {professionalFixture} from './fixtures/professional-monitoring.mjs';
import {auxiliaryAsset} from '../features/auxiliary/native-assets.mjs';
import {mountAuxiliarySurface} from '../features/auxiliary/v2/runtime.mjs';

const host=document.querySelector('#surface'),result=document.querySelector('#result'),checks=[],fixture=professionalFixture();
const check=(name,pass)=>{checks.push({name,pass:!!pass});if(!pass)throw Error(name);};
let visible=[],context;
const page=mountAuxiliarySurface(host,{snapshot:fixture.snapshot(),asset:auxiliaryAsset,onVisiblePoints(ids){visible=ids;},onRendered(_root,next){context=next;}});
const click=selector=>host.querySelector(selector).click();
const rows=()=>[...host.querySelectorAll('.aux-device-list tbody tr[data-dom-key]')].map(row=>row.dataset.domKey);
try{
  click('.bottom-navigation [data-view="monitoring"]');
  click('[data-mode="cards"]');
  check('在线监测汇集七台专业量测和电源设备',context.equipmentIds.length===7&&context.equipmentIds.includes('transformer')&&context.equipmentIds.includes('dcPower'));
  click('.bottom-navigation [data-view="water"]');
  click('[data-mode="cards"]');
  check('原有泵阀设备保留在给排水页',rows().join(',')==='other');
  click('.bottom-navigation [data-view="monitoring"]');
  click('[data-mode="cards"]');
  const category=host.querySelector('[data-change="equipment-category"]');
  category.value='power';
  category.dispatchEvent(new Event('change',{bubbles:true}));
  check('电源设备按原分类筛选',rows().sort().join(',')==='acPower,dcPower,ups');
  category.focus();
  for(let i=0;i<25;i++){
    fixture.readings['["n","dcPower.acLoss"]'].state.point.receivedTime.nanos=i;
    page.update(fixture.snapshot());
  }
  check('实时刷新保留分类和值所对应的输入范围',category.isConnected&&category.value==='power'&&document.activeElement===category&&visible.includes('dcPower.acLoss'));
  click('[data-mode="map"]');
  check('位置图收到相同电源设备范围',[...context.equipmentIds].sort().join(',')==='acPower,dcPower,ups');
  click('[data-mode="cards"]');
  click('.aux-device-list [data-device="dcPower"]');
  const drawer=()=>host.querySelector('#overlay .drawer');
  check('直流电源详情保留角色及独立历史入口',drawer().textContent.includes('交流供电')&&!!drawer().querySelector('[data-point-action="history"]'));
  fixture.readings['["n","dcPower.acLoss"]'].state.point.value.value=false;
  page.update(fixture.snapshot());
  check('反向极性 false 在相同详情中更新为失电',drawer().textContent.includes('交流失电'));
  page.update(fixture.snapshot({preview:true}));
  check('草稿预览中的点值操作禁止读取真实数据',[...drawer().querySelectorAll('[data-point-action]')].every(button=>button.disabled));
  page.destroy();
  result.dataset.passed='true';
  result.textContent=checks.map(item=>'✓ '+item.name).join('\n');
}catch(error){result.textContent=error.message+'\n'+JSON.stringify(checks);result.dataset.passed='false';}
