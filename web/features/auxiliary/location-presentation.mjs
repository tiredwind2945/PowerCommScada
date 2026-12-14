const icons={air:'air-conditioner',fan:'fan',sensor:'environment',water:'drop',smoke:'fire',manual:'fire',door:'door',infrared:'security',light:'lighting',pump:'drop',level:'drop',levelMm:'drop',sf6:'chart',gasDensity:'chart',pd:'chart',oil:'environment',ups:'power',sounder:'alarm',heat:'environment',gas:'chart',firePanel:'fire',fence:'security',weather:'environment'};
const number=value=>typeof value==='number'?String(Number(value.toFixed(2))):String(value??'—');
export function locationDevicePresentation(device,{fieldLimit=4}={}){
  const {type,sample}=device.card;
  const visual=type.id==='generic'?type.visual:null,visualId=visual&&visual.id!=='generic'?visual.id:type.id;
  const roles=type.roles.filter(role=>role.bound);
  const display=role=>sample.unknown||!role.current?'—':role.type==='singlePoint'
    ?typeof sample.values[role.id]==='boolean'?(sample.values[role.id]?role.on:role.off):'未知'
    :number(sample.values[role.id])+(role.unit||'');
  const readings=['sensor','level','levelMm','sf6','gasDensity','pd','oil','generic'].includes(type.id)?roles.filter(role=>role.type==='analog').slice(0,2).map(role=>({label:role.name,value:sample.unknown||!role.current?'—':number(sample.values[role.id]),unit:role.unit||''})):[];
  const fields=roles.slice(0,fieldLimit).map(role=>({label:role.name,value:display(role)}));
  if(type.id==='generic'&&!roles.length)fields.splice(0,fields.length,...device.readings.slice(0,fieldLimit).map(row=>({label:row.label,value:!sample.unknown&&row.current?row.value+(row.unit||''):'—'})));
  // This is a display abbreviation only; stable identities and classification
  // continue to come from equipmentId/category and persisted associations.
  const rawCode=device.name.match(/\b(?:S|M)\d+\b/)?.[0]||device.code?.split(':').at(-1)?.toUpperCase()||device.name;
  const code=/^EQUIPMENT-[A-F0-9]{40}$/.test(rawCode)?'ID '+rawCode.slice(10,16):rawCode.length>16?rawCode.slice(0,7)+'…'+rawCode.slice(-5):rawCode;
  return {icon:icons[visualId]||visual?.icon||device.icon||'devices',visualId,typeLabel:visual&&visualId!=='generic'?visual.label:type.id!=='generic'?type.name:'',code,tone:({unknown:'offline'})[sample.tone]||sample.tone,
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
    return {key,equipmentId:anchor.equipmentId,x:anchor.x+anchor.width/2,y:anchor.y+anchor.height/2,placementStatus:anchor.placementStatus||'manual',label:anchor.placementStatus?anchor.text:''};
  });
}
