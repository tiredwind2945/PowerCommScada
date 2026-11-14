import {defaultPoint} from '../../shared/point-ui/model.mjs';

const supportedTypes=new Set(['single_point','double_point','analog','counter']);
export function canInsertPoint(point,channelId='') {
  return supportedTypes.has(point.type)&&point.inputs.some(input=>!channelId||input.channelId===channelId);
}

// A new point has its own identity. Source addresses and history/state semantics
// are never copied or shifted when preparing a row for insertion.
export function createPointEntry({reference,channelId='',channelOptions=[],makeId}={}) {
  if(reference&&!canInsertPoint(reference,channelId))throw Error('该点没有可用于插入的 IEC 104 输入。');
  const id=makeId||((prefix)=>{
    if(!globalThis.crypto?.getRandomValues)throw Error('浏览器无法生成点位标识，请使用受支持的浏览器。');
    return `${prefix}-${Array.from(globalThis.crypto.getRandomValues(new Uint8Array(16)),byte=>byte.toString(16).padStart(2,'0')).join('')}`;
  });
  const point=defaultPoint(reference?.type);
  const source=reference?.inputs.find(input=>!channelId||input.channelId===channelId);
  point.id=id('p');point.inputs[0].bindingId=id('b');point.inputs[0].ioa='';
  point.inputs[0].channelId=channelId||source?.channelId||(channelOptions.length===1?channelOptions[0].id:'');
  if(source)point.inputs[0].typeId=source.typeId;
  if(reference)point.unit=reference.unit;
  return point;
}
