import {defaultPoint,pointTypeLabel} from '../../shared/point-ui/model.mjs';

export const maintenancePointTypeLabel=type=>type==='single_point'?'单点遥信':type==='double_point'?'双点遥信':pointTypeLabel(type);
export const pointAddressGroup=type=>['single_point','double_point'].includes(type)?'signal':type==='analog'?'measurement':type;

export const maintenancePointKinds = [['signal', '遥信'], ['measurement', '遥测'], ['other', '其他']];
export function maintenancePointKind(type) {
  const group = pointAddressGroup(type);
  return ['signal', 'measurement'].includes(group) ? group : 'other';
}

export function nextPointAddresses(points) {
  const result={};
  for(const point of points){
    if(!point.channelId||!Number.isInteger(point.address)||point.address<0||point.address>0xffffff)continue;
    const groups=Object.hasOwn(result,point.channelId)?result[point.channelId]:(result[point.channelId]={});const group=pointAddressGroup(point.type);
    groups[group]=Math.max(groups[group]??0,point.address);
  }
  for(const groups of Object.values(result))for(const group of Object.keys(groups))groups[group]=groups[group]>=0xffffff?'':groups[group]+1;
  return result;
}
export const suggestedPointAddress=(addresses,channelId,type)=>channelId?(Object.hasOwn(addresses,channelId)?addresses[channelId][pointAddressGroup(type)]??1:1):'';

const supportedTypes=new Set(['single_point','double_point','analog','counter']);
export function canInsertPoint(point,channelId='') {
  return supportedTypes.has(point.type)&&point.inputs.some(input=>!channelId||input.channelId===channelId);
}

// A new point has its own identity. Source addresses and history/state semantics
// are never copied or shifted when preparing a row for insertion.
export function createPointEntry({reference,channelId='',channelOptions=[],makeId,automaticAddress=false,type}={}) {
  if(reference&&!canInsertPoint(reference,channelId))throw Error('该点没有可用于插入的 IEC 104 输入。');
  const id=makeId||((prefix)=>{
    if(!globalThis.crypto?.getRandomValues)throw Error('浏览器无法生成点位标识，请使用受支持的浏览器。');
    return `${prefix}-${Array.from(globalThis.crypto.getRandomValues(new Uint8Array(16)),byte=>byte.toString(16).padStart(2,'0')).join('')}`;
  });
  const point=defaultPoint(reference?.type||type);
  const source=reference?.inputs.find(input=>!channelId||input.channelId===channelId);
  if(automaticAddress&&reference&&(!Number.isInteger(source?.ioa)||source.ioa<0||source.ioa>=0xffffff))throw Error('参考点的采集地址无法继续编号。');
  point.id=id('p');point.inputs[0].bindingId=id('b');point.inputs[0].ioa=automaticAddress&&reference?source.ioa+1:'';
  point.inputs[0].channelId=channelId||source?.channelId||(channelOptions.length===1?channelOptions[0].id:'');
  if(source)point.inputs[0].typeId=source.typeId;
  if(reference)point.unit=reference.unit;
  return point;
}
