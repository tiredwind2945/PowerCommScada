import {normalizePointName} from '../../../shared/point-recognition/index.mjs';

// Review evidence only: never a merge key, ownership assignment or binding rule.
const normal=value=>normalizePointName(value).replace(/\s/g,'');
function identity(device,pointMap){
 const name=normal(device.name),match=/^温湿度(?:传感器)?(\d+)(?:号)?_(.+)$/.exec(name);
 if(!match||!device.stationId||!device.pointBindings.length)return null;
 const source=device.pointBindings.map(b=>pointMap.get(b.pointId));
 if(source.some(p=>!p))return null;
 const channels=new Set();
 for(const point of source){const inputs=point.inputs??point.iec104Inputs;if(!Array.isArray(inputs)||!inputs.length)return null;for(const input of inputs){if(!input.channelId)return null;channels.add(input.channelId);}}
 if(channels.size!==1)return null;
 return {key:JSON.stringify([device.stationId,[...channels][0],match[1]]),location:match[2],prefix:name,source};
}
const room=value=>value.replace(/#(\d+)/g,'$1#');
export function equipmentNameReviews(directory,pointMap,unmatched){
 const identities=new Map(),measurements=new Map();
 for(const device of directory.equipment){
  const found=identity(device,pointMap);if(!found)continue;identities.set(device.equipmentId,found);
  const measured=found.source.filter(p=>p.type==='analog'&&[['温度',['C','℃','°C']],['湿度',['%']]].some(([label,units])=>normal(p.name)===found.prefix+'_'+label&&units.includes(p.unit)));
  if(!['温度','湿度'].every(label=>measured.filter(p=>normal(p.name)===found.prefix+'_'+label).length===1))continue;
  const bucket=measurements.get(found.key)||[];bucket.push({equipmentId:device.equipmentId,name:device.name,location:found.location,points:measured.map(p=>({name:p.name,unit:p.unit}))});measurements.set(found.key,bucket);
 }
 return unmatched.map(row=>{
  if(row.typeId!=='sensor')return row;
  const source=identities.get(row.equipmentId);if(!source||!source.source.every(p=>p.type==='single_point'&&['通信中断','通讯中断','通信异常报警','通讯异常报警'].some(label=>normal(p.name)===source.prefix+'_'+label)))return row;
  const others=(measurements.get(source.key)||[]).filter(d=>d.equipmentId!==row.equipmentId);if(!others.length)return row;
  return {...row,reason:'本记录只有通信状态点；同站同通道的同编号设备另有温湿度测点，名称位置不一致，需人工确认是否为同一设备。',nameReview:{sourcePoints:source.source.slice(0,8).map(p=>p.name),totalCandidates:others.length,candidates:others.slice(0,5).map(d=>({...d,difference:room(d.location)===room(source.location)?'房间编号写法不同':room(d.location).startsWith(room(source.location))||room(source.location).startsWith(room(d.location))?'位置描述详略不同':'房间位置不一致，不能仅凭编号合并'}))}};
 });
}
