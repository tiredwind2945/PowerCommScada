// Presentation vocabulary for explicitly named engineering signals. Equipment
// names, point IDs, numeric values and generic booleans never classify a device.
const binarySignals=Object.freeze({
  '运行状态':{role:'operation',on:'运行中',off:'已停止',unknown:'未知'},
  '自动模式':{role:'mode',on:'自动',off:'手动',unknown:'模式未知'},
  '设备故障':{role:'fault',on:'故障',off:'正常',unknown:'未知'}
});
export function compactSignalLabel(deviceName,label){
  const name=String(deviceName||''),full=String(label||'');
  if(!name||!full.toLowerCase().startsWith(name.toLowerCase()))return full;
  const suffix=full.slice(name.length);
  return /^[\s·:：*＊#_\-]/.test(suffix)?suffix.replace(/^[\s·:：*＊#_\-]+/,'')||full:full;
}
// Compact only the calendar display; exact source text remains in the tooltip.
// Truncate to milliseconds without rounding into another second or changing
// source precision/trust annotations and out-of-calendar fallback values.
export function compactPointTime(text){
  return String(text).replace(/(\d{2}:\d{2}:\d{2}\.\d{3})\d+(?= UTC(?: ·|$))/g,'$1');
}
export function binarySignalPresentation(row,label){
  const signal=Object.hasOwn(binarySignals,label)?binarySignals[label]:null;
  if(!signal||row.valueKind!=='singlePoint')return null;
  const active=row.current&&['true','false'].includes(row.value)?row.value==='true':null;
  return {role:signal.role,active,text:active===null?signal.unknown:active?signal.on:signal.off};
}
