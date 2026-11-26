// One fixed business taxonomy drives the bottom bar, homepage tree and page titles.
export const auxiliarySections=Object.freeze([
 {id:'environment',label:'环境监控',icon:'environment',image:'environment',desc:'温湿度 · 空调 · 水浸'},
 {id:'monitoring',label:'在线监测',icon:'chart',image:'monitoring',desc:'设备量测 · 电源 · 其他设备'},
 {id:'security',label:'安全防卫',icon:'security',image:'security',desc:'门禁 · 入侵 · 防区状态'},
 {id:'fire',label:'火灾消防',icon:'fire',image:'fire',desc:'探测器 · 手报 · 分区状态'},
 {id:'water',label:'给排水监控',icon:'drop',image:'equipment',desc:'水位 · 水泵 · 阀门状态'},
 {id:'lighting',label:'灯光控制',icon:'lighting',image:'lighting',desc:'照明回路 · 开关状态'},
 {id:'emergency',label:'应急照明',icon:'lighting',image:'lighting',desc:'独立应急照明业务尚未接入',deferred:true},
 {id:'inspection',label:'智能巡视',icon:'eye',image:'inspection',desc:'巡视任务与执行记录尚未接入',deferred:true},
].map(Object.freeze));
export const equipmentCategories=Object.freeze(['power','water','general']);
// Legacy equipment categories stay reachable without becoming a ninth business module.
export const sectionForModule=module=>['power','general','equipment'].includes(module)?'monitoring':module;
export const sectionForDevice=device=>sectionForModule(device.module);
export const sectionDevices=(devices,section,enabledModules)=>devices.filter(device=>enabledModules.includes(device.module)&&sectionForDevice(device)===section);
