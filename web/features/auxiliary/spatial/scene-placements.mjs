import {deviceModel} from './device-models.mjs';
import {deviceLocationContext} from '../environment-overview.mjs';

// These keys exist only inside a published station and subsystem. Never use a
// name, scene slot, mesh, or automatic placement as a source of telemetry.
export function sceneModel(device){
  if(device.spatialInstanceId||device.spatialStale||device.module==='general')return '';
  const family=deviceModel(device);
  const name=(device.name||'').normalize('NFKC').replace(/^【模拟】/,'');
  if(family==='density')return 'relay';
  if(family==='infrared'&&/^双鉴/.test(name))return 'dual';
  if(family==='access'&&/^门禁(?!控制器)/.test(name))return 'reader';
  if(family==='cooler'&&/^空调内机/.test(name))return 'indoor';
  if(family==='pump'&&/集水井/.test(name))return 'sump';
  if(family==='lamp'&&/应急/.test(name))return 'emergency';
  return family;
}

const families={
  gas:'SF₆ 监测',gasPanel:'SF₆ 主机',climate:'温湿度',leak:'水浸',axial:'轴流风机',jet:'诱导风机',
  blower:'离心风机',indoor:'空调内机',cooler:'空调',weather:'微气象',core:'铁芯夹件',relay:'SF₆ 密度',
  dual:'双鉴探测器',infrared:'红外探测',access:'门禁控制器',reader:'门禁读卡器',beam:'红外对射',
  contact:'门磁',fence:'电子围栏',fencePanel:'围栏主机',float:'水位开关',level:'水位监测',
  pump:'排水泵',sump:'潜水泵',lamp:'照明',emergency:'应急灯',smoke:'感烟探测器',
};
const collator=new Intl.Collator('zh-CN',{numeric:true});
function groupFor({device,model}){
  if(!model)return ['manual','手工关联'];
  if(device.name.startsWith('【模拟】'))return ['simulated','模拟设备'];
  const area=deviceLocationContext(device);
  if(area.source==='directory')return [area.key,area.path||area.label];
  // A circuit or type is a browsing group, never a room assignment.
  if(model==='relay'){
    const feeder=device.name.match(/[_·]([^_·]+?)(?:开关|线路|母线|电缆仓|PT)SF6表计$/i)?.[1];
    if(feeder)return ['feeder:'+feeder,feeder+' · SF₆ 密度'];
  }
  return ['family:'+model,families[model]||'其他设备'];
}

// Keep a room together. Large groups use the same shell with at most six
// individually selectable instruments per view, in stable installation order.
export function sceneGroups(items){
  const byKey=new Map();
  for(const item of items){
    const [key,label]=groupFor(item);
    if(!byKey.has(key))byKey.set(key,{key,label,items:[]});
    byKey.get(key).items.push(item);
  }
  const groups=[...byKey.values()].sort((a,b)=>Number(b.key==='manual')-Number(a.key==='manual')
    ||b.items.length-a.items.length||collator.compare(a.label,b.label)||collator.compare(a.key,b.key));
  return groups.flatMap(({key,label,items})=>{
    if(key==='manual')return [{key,label,items}];
    items.sort((a,b)=>collator.compare(a.model,b.model)||collator.compare(a.device.name,b.device.name)
      ||collator.compare(a.device.id,b.device.id));
    const count=Math.ceil(items.length/6),size=Math.ceil(items.length/count);
    return Array.from({length:count},(_,i)=>({key:JSON.stringify([key,i]),
      label:label+(count>1?' · '+(i+1)+'/'+count:''),items:items.slice(i*size,(i+1)*size)}));
  });
}

export function sceneCaption(device){
  const name=device.name.replace(/^SF6密度继电器远传[_·]/i,'').replace(/SF6表计$/i,'')
    .replace(/^铁芯夹件电流远传[_·]/,'').replace('铁芯夹件电流表计','铁芯夹件');
  if(/集水井/.test(name))return name.replace(/_电缆层[^_]+_/,' · ').replace(/_电缆层.+/,'');
  // Keep the suffix that differentiates circuits with the same equipment number.
  const short=name.replace(/_(?:110|10)kV开关室(?=.)/i,'_').replace(/_(?:110|10)kV开关室$/i,'')
    .replace(/^温湿度传感器/,'温湿度').replace(/^照明灯/,'照明').replace(/^空调内机/,'内机');
  return short.replace(/_/g,' · ');
}
