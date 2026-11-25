// The v2 bottom bar keeps online monitoring separate from equipment controls.
export const auxiliarySections=Object.freeze([
 {id:'environment',label:'环境监测',icon:'environment',desc:'温湿度 · 空调 · 水位水浸'},
 {id:'monitoring',label:'在线监测',icon:'chart',desc:'SF₆ · 局放 · 设备量测'},
 {id:'fire',label:'消防系统',icon:'fire',desc:'探测器 · 手报 · 分区状态'},
 {id:'security',label:'安防系统',icon:'security',desc:'门禁 · 入侵 · 防区状态'},
 {id:'lighting',label:'照明控制',icon:'lighting',desc:'照明回路 · 开关状态'},
 {id:'equipment',label:'设备监测',icon:'devices',desc:'电源 · 泵阀 · 其他设备'},
].map(Object.freeze));
export const equipmentCategories=Object.freeze(['power','water','general']);
export const sectionForModule=module=>equipmentCategories.includes(module)?'equipment':module;
export const sectionForDevice=device=>device.module==='water'&&(device.card?.type.id==='level'||device.type==='level')?'environment':sectionForModule(device.module);
export const sectionDevices=(devices,section,enabledModules)=>devices.filter(device=>enabledModules.includes(device.module)&&sectionForDevice(device)===section);
