const icons={air:'fan',fan:'fan',sensor:'environment',water:'drop',smoke:'fire',manual:'fire',door:'door',infrared:'security',light:'lighting',pump:'drop',level:'drop',sf6:'chart',pd:'chart',oil:'environment',ups:'power'};
const number=value=>typeof value==='number'?String(Number(value.toFixed(2))):String(value??'—');
export function locationDevicePresentation(device){
  const {type,sample}=device.card;
  const roles=type.roles.filter(role=>role.bound);
  const display=role=>sample.unknown||!role.current?'—':role.type==='singlePoint'
    ?typeof sample.values[role.id]==='boolean'?(sample.values[role.id]?role.on:role.off):'未知'
    :number(sample.values[role.id])+(role.unit||'');
  const readings=['sensor','level','sf6','pd','oil'].includes(type.id)?roles.filter(role=>role.type==='analog').slice(0,2).map(role=>({label:role.name,value:sample.unknown||!role.current?'—':number(sample.values[role.id]),unit:role.unit||''})):[];
  const fields=roles.slice(0,4).map(role=>({label:role.name,value:display(role)}));
  if(type.id==='generic')fields.splice(0,fields.length,...device.readings.slice(0,4).map(row=>({label:row.label,value:row.current?row.value+(row.unit||''):'—'})));
  // This is a display abbreviation only; stable identities and classification
  // continue to come from equipmentId/category and persisted associations.
  const code=device.name.match(/\b(?:S|M)\d+\b/)?.[0]||device.code?.split(':').at(-1)?.toUpperCase()||device.name;
  return {icon:icons[type.id]||'devices',code,tone:({unknown:'offline'})[sample.tone]||sample.tone,
    status:sample.status,readings,fields,summary:fields.map(field=>field.value).join(' · ')||'未绑定',
    location:device.room.split(' / ').at(-1),sourceClock:device.sourceTime.match(/\d{2}:\d{2}:\d{2}/)?.[0]||device.sourceTime};
}

export function locationMarkers(scene,devices){
  const directory=new Map(devices.map(device=>[device.equipmentId,device])),groups=new Map();
  for(const element of scene.elements){
    if(!directory.has(element.equipmentId))continue;
    const key=JSON.stringify([element.equipmentId,element.groupId||'']);
    if(!groups.has(key))groups.set(key,[]);groups.get(key).push(element);
  }
  return [...groups].map(([key,elements])=>{
    const anchor=elements.find(element=>!['text','value','wire'].includes(element.kind))||elements[0];
    return {key,equipmentId:anchor.equipmentId,x:anchor.x+anchor.width/2,y:anchor.y+anchor.height/2};
  });
}
