// These are visual families only. Never infer an ID, a location, a measurement
// or a control binding from a label. The original published ID drives picking.
const typed={
  sensor:'climate',air:'cooler',fan:'axial',infrared:'infrared',door:'contact',light:'lamp',
  pump:'pump',level:'level',levelMm:'level',water:'leak',smoke:'smoke',gasDensity:'density',sf6:'gas',
};
const families={
  environment:[
    [/^离心风机/,'blower'],[/^诱导风机/,'jet'],[/^(变频|防爆|轴流)?风机/,'axial'],
    [/^(SF6|六氟化硫)监测主机/,'gasPanel'],[/^(SF6|六氟化硫)(监测|探测)/,'gas'],
    [/^微气象/,'weather'],[/^温湿度/,'climate'],[/^空调/,'cooler'],[/^水浸/,'leak'],
  ],
  water:[[/^(集水井水位开关|\d+#集水井.*水位[高低])/,'float'],[/^水位/,'level'],[/^(排水泵|水泵)/,'pump']],
  security:[
    [/^电子围栏主机/,'fencePanel'],[/^电子围栏/,'fence'],[/^门禁/,'access'],[/^门磁/,'contact'],
    [/^红外对射/,'beam'],[/^(双鉴|红外探测)/,'infrared'],
  ],
  fire:[[/^(感烟|烟感|烟雾)/,'smoke']],
  lighting:[[/^(照明灯|灯光)/,'lamp']],
  monitoring:[[/^(SF6|六氟化硫)密度/,'density'],[/^铁芯夹件/,'core']],
};
export function deviceModel(device){
  const name=(device.name||'').normalize('NFKC').replace(/^【模拟】/,'').replace(/\s/g,'').toUpperCase();
  const type=device.card?.type;
  const key=type?.id==='generic'?type.visual?.id:type?.id;
  const family=families[device.module]?.find(([pattern])=>pattern.test(name))?.[1];
  if(family&&(!typed[key]||['fan','door','infrared','level','levelMm','sf6'].includes(key)))return family;
  return typed[key]||family||'';
}

export function deviceDrawing(entries,stationId,id,preferred){
  const matches=entries.filter(entry=>!entry.overBudget&&(!entry.stationId||entry.stationId===stationId)
    &&entry.equipmentIds.includes(id));
  return matches.find(entry=>entry.screenId===preferred)||matches[0];
}

export function selectedPage(devices,id,size){
  const index=id?devices.findIndex(device=>device.id===id):-1;
  return index<0?null:Math.floor(index/size);
}
