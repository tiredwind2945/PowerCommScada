// Translate the existing typed, quality-checked projection into v2 view fields.
// Never recognize devices by their names or infer command bindings from points.
const valueNumber=value=>value!==null&&value!==undefined&&value!==''&&Number.isFinite(Number(value))&&!(typeof value==='string'&&(value.replace(/[^0-9]/g,'').length>15||/^[-+]?\d+$/.test(value)&&!Number.isSafeInteger(Number(value))))?Number(value):null;
export function v2Snapshot(snapshot){
 return {...snapshot,devices:snapshot.devices.map(device=>{
  const type=device.card?.type,roles=type?.roles||[],values=device.card?.sample.values||{};
  const role=id=>roles.find(role=>role.id===id),number=id=>role(id)?.current?valueNumber(values[id]):null;
  const definition=type?.id==='generic'?device.type:type?.id||device.type;
  const primary=definition==='gasDensity'?role('density'):definition==='levelMm'?role('level'):roles.find(role=>role.type==='analog'&&role.current),measurement=primary?valueNumber(values[primary.id]):null;
  const known=device.status!=='offline';
  let value=device.value,unit=device.unit;
  if(['air','fan','pump'].includes(definition))value=role('running')?.current?(values.running?'运行':'待机'):'待同步';
  if(definition==='light')value=role('state')?.current?(values.state?'开启':'关闭'):'待同步';
  if(definition==='door')value=role('open')?.current?(values.open?'开启':'关闭'):'待同步';
  if(definition==='infrared')value=role('alarm')?.current?(values.alarm?'触发':'未触发'):'待同步';
  if(definition==='water')value=role('alarm')?.current?(values.alarm?'检出':'未检出'):'待同步';
  if(['sf6','gasDensity','pd','oil','level','levelMm','ups'].includes(definition)){value=primary?.current?(values[primary.id]??null):null;unit=primary?.unit||'';}
  // No electrical role proves the UPS's supply mode. Show its measured voltage.
  const limits={};for(const [id,threshold] of Object.entries(device.card?.sample.thresholds||{}))if(Number.isFinite(threshold.value))limits[id]={upper:threshold.value};
  if(primary&&limits[primary.id])limits.value=limits[primary.id];
  return {...device,type:definition==='ups'?'quantity':definition==='generic'?device.type:definition,monitoringMetric:primary?.name||'',exactNumericOnly:typeof value==='string'&&valueNumber(value)===null,value,unit,quality:known?'good':'unknown',temperature:number('temperature'),humidity:number('humidity'),limits,
   control:{writable:false,mode:role('auto')?.current?(values.auto?'自动':'手动'):'待同步',target:number('setpoint'),targetUnit:role('setpoint')?.unit||'',modes:[]},
   controlSource:'已发布设备动作',history:[]};
 })};
}
