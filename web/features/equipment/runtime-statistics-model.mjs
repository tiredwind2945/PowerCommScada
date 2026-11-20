const object=value=>!!value&&typeof value==='object'&&!Array.isArray(value);
const exact=(value,required,optional=[])=>object(value)&&required.every(k=>Object.hasOwn(value,k))&&Object.keys(value).every(k=>required.includes(k)||optional.includes(k));
const id=value=>typeof value==='string'&&/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$(?![\s\S])/.test(value);
export const statisticsValueKinds=Object.freeze({singlePoint:'单点状态',doublePoint:'双点状态',enumeration:'枚举状态',int64:'有符号整数状态',uint64:'无符号整数状态'});
const semantic=kind=>({singlePoint:'single_point',doublePoint:'double_point',enumeration:'enumeration',int64:'analog',uint64:'analog'})[kind];
export function statisticsMappingValue(kind,value){
  if(kind==='singlePoint')return typeof value==='boolean';
  if(typeof value!=='string')return false;
  if(kind==='doublePoint')return ['on','off'].includes(value);
  if(kind==='enumeration')return value.length>0&&value.length<=128;
  if(!['int64','uint64'].includes(kind)||!(/^(0|-?[1-9][0-9]{0,19})$(?![\s\S])/).test(value))return false;
  const n=BigInt(value);return kind==='int64'?n>=-9223372036854775808n&&n<=9223372036854775807n:n>=0n&&n<=18446744073709551615n;
}
export function runtimeStatisticsErrors(device){
  if(!Object.hasOwn(device,'runtimeStatistics'))return [];
  const c=device.runtimeStatistics;
  if(!exact(c,['schemaVersion','enabled','running'],['fault'])||c.schemaVersion!==1||typeof c.enabled!=='boolean')return ['设备运行统计配置无效。'];
  for(const s of [c.running,...Object.hasOwn(c,'fault')?[c.fault]:[]]){
    if(!exact(s,['slotId','valueKind','activeValues','inactiveValues'])||!id(s.slotId)||!Object.hasOwn(statisticsValueKinds,s.valueKind))return ['运行统计状态映射无效。'];
    if([s.activeValues,s.inactiveValues].some(a=>!Array.isArray(a)||!a.length||a.length>32||a.some(v=>!statisticsMappingValue(s.valueKind,v))))return ['运行统计必须配置有效的正反状态值，各最多32项。'];
    const values=[...s.activeValues,...s.inactiveValues].map(v=>JSON.stringify(v));
    if(new Set(values).size!==values.length)return ['运行统计状态集合不能重复或重叠。'];
    const slot=device.slots?.find(p=>p.slotId===s.slotId);
    if(!slot?.allowedPointTypes?.includes(semantic(s.valueKind)))return ['运行统计必须引用类型相容的现有状态槽。'];
    if(c.enabled&&!device.pointBindings?.some(b=>b.slotId===s.slotId))return ['启用运行统计必须绑定运行及已配置故障槽。'];
  }
  return [];
}
export function mappedStatisticsState(signal,value){
  if(!signal||!object(value)||value.kind!==signal.valueKind)return null;
  const key=value.kind==='enumeration'?'code':'value';
  if(!exact(value,['kind',key])||!statisticsMappingValue(value.kind,value[key]))return null;
  return signal.activeValues.includes(value[key])?true:signal.inactiveValues.includes(value[key])?false:null;
}
