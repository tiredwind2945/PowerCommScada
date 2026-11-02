// Explicit demo engineering data; never imported by the product Web bundle.
import {DEVICES} from '../../../web/dev/prototypes/aux-control-review/demo-data.mjs';
export const modules = {fire:'消防',security:'安防',monitoring:'在线监测',environment:'环境',lighting:'照明控制',water:'给排水'};
const bit=(key,label,value=false,alarm=false)=>({key,label,type:'single_point',unit:'',value,amplitude:0,...(alarm?{alarm:{kind:'booleanEquals',threshold:0},alarmValue:true}:{})});
const analog=(key,label,unit,value,amplitude=0,threshold=null)=>({key,label,type:'analog',unit,value,amplitude,...(threshold===null?{}:{alarm:{kind:'analogHigh',threshold},alarmValue:threshold*1.1})});
function slots(d){
  const fault=()=>bit('fault','设备故障',false,true);
  switch(d.type){
    case 'sensor':return [analog('temperature','温度','C',d.id==='t2'?29:25.6,1.1,32),analog('humidity','湿度','%',54.2,3,75),fault()];
    case 'smoke':return [bit('alarm','烟雾报警',false,true),fault()];
    case 'manual':return [bit('alarm','手动报警',false,true),fault()];
    case 'door':return [bit('open','门开启'),bit('timeout','门开超时',false,true),bit('tamper','防拆报警',false,true)];
    case 'infrared':return [bit('alarm','入侵报警',false,true),bit('armed','布防状态',true),fault()];
    case 'air':return [bit('running','运行状态',d.id==='ac1'),analog('setpoint','设定温度','C',24),analog('current','工作电流','A',3.6,.2),fault()];
    case 'fan':return [bit('running','运行状态',true),bit('auto','自动模式',true),fault()];
    case 'water':return [bit('alarm','水浸报警',false,true),fault()];
    case 'ups':return [analog('inputVoltage','输入电压','V',220,1.4),analog('outputVoltage','输出电压','V',220,.6),analog('batteryVoltage','电池电压','V',216,1.2),analog('load','负载率','%',36,2),bit('bypass','旁路状态'),fault()];
    case 'light':return [bit('state','照明开关',d.id!=='l3'),bit('auto','自动模式',true),analog('current','回路电流','A',1.8,.15),fault()];
    case 'pump':return [bit('running','水泵运行',d.id==='p2'),bit('auto','自动模式',true),analog('current','水泵电流','A',d.id==='p2'?4.2:0,d.id==='p2'?.3:0),fault()];
    case 'quantity':
      if(d.id==='sf6')return [analog('concentration','SF6 浓度','ppm',320,20,1000),analog('oxygen','氧气浓度','%',20.9,.1),fault()];
      if(d.id==='pd1')return [analog('discharge','局部放电量','pC',12.6,2,50),fault()];
      if(d.id==='oil1')return [analog('temperature','顶层油温','C',46.8,2,85),fault()];
      if(d.id==='level1')return [analog('level','集水井水位','m',.42,.08,1.2),bit('high','高水位报警',false,true),bit('low','低水位报警',false,true),fault()];
  }
  throw Error('Undefined explicit demo device type: '+d.id);
}
export function catalog(){
  const devices=DEVICES.map(d=>({id:d.id,module:d.module,type:d.type,name:d.name,room:d.room,floor:d.floor,x:d.x,y:d.y,slots:slots(d)}));
  const points=[];
  for(const [module,index] of Object.keys(modules).map((m,i)=>[m,i])){
    let ioa=(index+1)*1000;
    for(const device of devices.filter(d=>d.module===module))for(const slot of device.slots){
      points.push({...slot,sourcePointId:device.id+'.'+slot.key,name:device.name+' · '+slot.label,deviceId:device.id,equipmentCode:device.id,equipmentName:device.name,category:module,channelId:'aux-'+module,nodeId:'aux-node',ioa:++ioa,typeId:slot.type==='analog'?36:30,propertyCode:slot.key,floor:device.floor,room:device.room});
    }
  }
  return {schemaVersion:1,name:'北山 110kV 变电站 · 六模块辅控演示',projectId:'default-project',nodeId:'aux-node',modules,devices,points};
}
export function pointCsv(points){
  const fields=['sourcePointId','name','type','ioa','typeId','unit','equipmentCode','equipmentName','category','propertyCode'];
  const escape=value=>'"'+String(value??'').replaceAll('"','""')+'"';
  return fields.join(',')+'\n'+points.map(p=>fields.map(k=>escape(p[k])).join(',')).join('\n')+'\n';
}
