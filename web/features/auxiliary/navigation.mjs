// Fixed presentation sections, independent of the engineering module inventory.
// These groups never create capabilities, command bindings or configuration.
export const auxiliarySections=Object.freeze([
 {id:'fire',label:'消防系统',icon:'fire',desc:'探测器 · 手报 · 分区状态'},
 {id:'security',label:'安防门禁',icon:'security',desc:'门禁 · 入侵 · 防区状态'},
 {id:'environment',label:'环境监测',icon:'environment',desc:'温湿度 · 空调 · 水位水浸'},
 {id:'lighting',label:'照明控制',icon:'lighting',desc:'照明回路 · 开关状态'},
 {id:'equipment',label:'设备监测',icon:'chart',desc:'在线监测 · 电源 · 泵阀 · 未分类设备'},
 {id:'linkage',label:'联动管理',icon:'layers',desc:'联动方案 · 执行状态 · 运行记录'}
].map(Object.freeze));
export const equipmentCategories=Object.freeze(['monitoring','power','water','general']);
export const sectionForModule=module=>equipmentCategories.includes(module)?'equipment':module;
export function sectionForDevice(device){
 // Old projects can explicitly categorize a level sensor under water. Its
 // existing card type supplies display context; keep the original module/IDs.
 const type=device.card?.type.visual?.id||device.card?.type.id||device.type;
 return device.module==='water'&&type==='level'?'environment':sectionForModule(device.module);
}
export function sectionDevices(devices,section,enabledModules){
 const enabled=new Set(enabledModules);
 return devices.filter(device=>enabled.has(device.module)&&sectionForDevice(device)===section);
}
