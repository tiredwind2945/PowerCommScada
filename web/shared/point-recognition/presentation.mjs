import {recognizePointName,pointStructure} from './index.mjs';

const separators=text=>text.replace(/^[\s#_:、-]+|[\s#_:、-]+$/g,'').replace(/[#_]+/g,' · ');
const sf6Context=text=>separators(text.replace(/^SF\s*6[_-]?/i,'').replace(/SF\s*6$/i,''));

// A view label only. Original directory names, point names and IDs stay intact.
export function equipmentNamePresentation(device,rows=[]){
 const originalName=String(device.name||'');let recognition=recognizePointName({name:originalName}),source='name';
 if(recognition.device.status!=='matched')return {displayName:originalName,shortName:originalName,context:'',originalName,source};
 // Bare labels lost their room in older grouping rules. Use only the device's
 // own bound names, and only when all names agree on one explicit group.
 if(['空调','风机','温湿度','SF6','SF6监测'].includes(recognition.normalizedName)){
  const bound=rows.filter(row=>row.pointId).map(row=>recognizePointName({name:row.pointName||row.label}));
  const groups=bound.map(result=>pointStructure(result));
  if(groups.length&&groups.every((group,index)=>group.automatic&&bound[index].device.id===recognition.device.id)&&new Set(groups.map(group=>group.groupName)).size===1){
   recognition=recognizePointName({name:groups[0].groupName});source='pointName';
  }
 }
 const group=pointStructure(recognition).groupName||recognition.normalizedName;
 const recognized=recognizePointName({name:group}),id=recognition.device.id;
 let shortName='',context='';
 if(id==='air'){
  const match=group.match(/^(.*?)空调(\d*)(.*)$/);
  if(match){shortName='空调'+match[2];context=separators([match[1],match[3]].filter(Boolean).join(' · '));}
 }else if(id==='sf6'){
  const parts=group.split('#'),terminal=parts.at(-1),number=terminal.match(/^(?:SF\s*6(?:监测)?|传感器)?(\d+)$/i);
  if(number){shortName='SF₆监测'+number[1];context=sf6Context(parts.slice(0,-1).join(' · '));}
 }
 if(!shortName){
  shortName=separators(recognized.subject||group);
  const hosts=recognized.prefixes.filter(prefix=>prefix.ruleId==='prefix.sf6Host'||prefix.ruleId==='prefix.sf6FanHost').map(prefix=>sf6Context(prefix.text)).filter(Boolean);
  if(hosts.length&&!hosts.every(host=>shortName.includes(host)))context=[...new Set(hosts)].join(' · ');
 }
 const displayName=[context,shortName].filter(Boolean).join(' · ');
 return {displayName:displayName||originalName,shortName:shortName||originalName,context,originalName,source};
}
