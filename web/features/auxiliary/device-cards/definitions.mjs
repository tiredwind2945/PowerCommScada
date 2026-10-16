const analog=(id,name,unit,required=true)=>({id,name,unit,type:'analog',required,units:unit==='℃'?['C','℃','°C']:[unit]});
const bit=(id,name,on,off,required=true)=>({id,name,type:'singlePoint',unit:'',units:[''],required,on,off});
const fault=(required=false)=>bit('fault','设备故障','故障','无故障',required);
const running=()=>bit('running','运行反馈','运行中','已停止');
const auto=()=>bit('auto','自动模式','自动','手动',false);
const alarm=(name,on)=>bit('alarm',name,on,'未报警');
const define=(id,name,module,roles)=>({id,name,module,category:`aux.${id}.v1`,roles});
export const cardDefinitions=Object.freeze([
 define('air','空调','environment',[running(),analog('setpoint','设定温度','℃'),analog('current','工作电流','A',false),fault(true),analog('roomTemperature','室温','℃',false)]),
 define('fan','风机','environment',[running(),auto(),fault(true)]),
 define('sensor','温湿度传感器','environment',[analog('temperature','温度','℃'),analog('humidity','湿度','%'),fault()]),
 define('water','水浸传感器','environment',[{...alarm('水浸报警','水浸报警'),off:'未检出'},fault()]),
 define('smoke','烟雾探测器','fire',[alarm('烟雾报警','烟雾报警'),fault()]),
 define('manual','手动报警按钮','fire',[{...alarm('手动报警','已触发'),off:'未触发'},fault()]),
 define('door','门磁','security',[bit('open','门开启','开启','关闭'),bit('timeout','开启超时','开启超时','未超时',false),bit('tamper','防拆报警','防拆报警','无防拆',false)]),
 define('infrared','红外／入侵探测器','security',[{...alarm('入侵报警','入侵报警'),off:'未触发'},bit('armed','布防反馈','已布防','已撤防',false),fault()]),
 define('light','照明回路','lighting',[bit('state','照明开关反馈','已开启','已关闭'),auto(),analog('current','回路电流','A',false),fault()]),
 define('pump','排水泵','water',[running(),auto(),analog('current','水泵电流','A',false),fault(true),analog('associatedLevel','关联液位','m',false)]),
 define('level','液位计','water',[analog('level','液位','m'),bit('high','高水位报警','高水位报警','未达高位',false),bit('low','低水位报警','低水位报警','未达低位',false),fault()]),
 define('sf6','SF₆／氧气监测','monitoring',[analog('concentration','SF₆ 浓度','ppm'),analog('oxygen','氧气浓度','%',false),fault()]),
 define('pd','局放监测','monitoring',[analog('discharge','局部放电量','pC'),fault()]),
 define('oil','油温监测','monitoring',[analog('temperature','顶层油温','℃'),fault(),analog('winding','绕组温度','℃',false)]),
 define('ups','UPS 电源','monitoring',[analog('outputVoltage','输出电压','V'),analog('load','负载率','%'),analog('inputVoltage','输入电压','V',false),analog('batteryVoltage','电池电压','V',false),bit('bypass','旁路状态','旁路投入','旁路未投入',false),fault()])
]);
export const cardDefinitionForCategory=category=>cardDefinitions.find(type=>type.category===category)||null;
export function configureCardType(device,typeId,makeId=()=>`slot-${crypto.randomUUID()}`){
 const type=cardDefinitions.find(type=>type.id===typeId);if(!type)return device;
 const slots=[...device.slots];
 for(const role of type.roles)if(!slots.some(slot=>slot.name===role.name))slots.push({slotId:makeId(),name:role.name,allowedPointTypes:[role.type==='analog'?'analog':'single_point'],unit:role.unit==='℃'?'C':role.unit,required:role.required});
 if(slots.length>128)throw new Error('设备槽位超过128项，请先整理已有槽位。');
 return {...device,category:type.category,configurationStatus:'pending',slots};
}
