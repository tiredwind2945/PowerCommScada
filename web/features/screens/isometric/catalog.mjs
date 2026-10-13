import {isometricMaterials} from './materials.mjs';
// Original, fixed-view SVG equipment illustrations. No imported model or executable resource.
const groups = [
  ['primary', '一次设备'], ['cabinets', '柜体与二次设备'], ['auxiliary', '站用与辅控'], ['site', '站区设施']
];
const definitions = [
  ['isoPowerTransformer', '油浸主变压器', 'primary', '主变 油浸 散热器'],
  ['isoDryTransformer', '干式变压器', 'primary', '干变 绕组'],
  ['isoStationTransformer', '站用变压器', 'primary', '站变 站用电'],
  ['isoCircuitBreaker', '户外断路器', 'primary', 'SF6 罐式 开关'],
  ['isoDisconnector', '隔离开关', 'primary', '刀闸 隔离'],
  ['isoEarthingSwitch', '接地开关', 'primary', '地刀 接地'],
  ['isoCurrentTransformer', '电流互感器', 'primary', 'CT TA 电流'],
  ['isoVoltageTransformer', '电压互感器', 'primary', 'PT TV 电压'],
  ['isoCvt', '电容式电压互感器', 'primary', 'CVT 电容分压'],
  ['isoSurgeArrester', '避雷器', 'primary', '氧化锌 防雷'],
  ['isoInsulator', '支柱绝缘子', 'primary', '绝缘 支柱'],
  ['isoCapacitorBank', '电容器组', 'primary', '无功补偿 电容'],
  ['isoReactor', '电抗器', 'primary', '限流 无功 线圈'],
  ['isoArcSuppressionCoil', '消弧线圈', 'primary', '接地补偿 消弧'],
  ['isoGisBay', 'GIS 组合电器', 'primary', 'GIS 气体绝缘 间隔'],
  ['isoBusDuct', '封闭母线', 'primary', '母线槽 母线桥'],
  ['isoSwitchgear', '高压开关柜', 'cabinets', '中压 手车柜 配电柜'],
  ['isoRingMainUnit', '环网柜', 'cabinets', 'RMU 环网'],
  ['isoLowVoltageCabinet', '低压配电柜', 'cabinets', '低压 动力 配电'],
  ['isoProtectionPanel', '继电保护屏', 'cabinets', '继保 保护 屏柜'],
  ['isoControlPanel', '测控屏', 'cabinets', '测控 控制 屏柜'],
  ['isoDcCharger', '直流充电屏', 'cabinets', '直流 充电 整流'],
  ['isoBatteryBank', '蓄电池组', 'cabinets', '电池 直流 储能'],
  ['isoUps', 'UPS 电源柜', 'cabinets', 'UPS 不间断电源'],
  ['isoCommunicationCabinet', '通信机柜', 'cabinets', '通信 网络 交换机 RTU'],
  ['isoCoolingFan', '冷却风机', 'auxiliary', '风机 散热 通风'],
  ['isoWaterPump', '排水泵', 'auxiliary', '水泵 排水'],
  ['isoAirConditioner', '工业空调', 'auxiliary', '空调 温控'],
  ['isoDieselGenerator', '柴油发电机组', 'auxiliary', '柴油 应急 发电'],
  ['isoWaterTank', '消防水箱', 'auxiliary', '水箱 储罐 消防'],
  ['isoValve', '电动阀门', 'auxiliary', '阀门 电动阀 管道'],
  ['isoCamera', '监控摄像机', 'auxiliary', '摄像头 视频 安防 CCTV'],
  ['isoFireCabinet', '消防器材柜', 'auxiliary', '消防 灭火 器材'],
  ['isoLightingPole', '站区照明灯', 'auxiliary', '照明 灯杆'],
  ['isoDoor', '设备间门', 'auxiliary', '门 设备间 通道'],
  ['isoBuilding', '配电室', 'site', '配电 建筑 设备房'],
  ['isoFence', '站区围栏', 'site', '围栏 围墙'],
  ['isoCableTrench', '电缆沟', 'site', '电缆 沟道 盖板'],
  ['isoGantry', '变电站构架', 'site', '构架 龙门架 支架'],
  ['isoOilPit', '事故油池', 'site', '油池 集油 储油']
];
export const isometricGroups = Object.freeze(groups.map(([id, label]) => Object.freeze({id, label})));
export const isometricSymbols = Object.freeze(definitions.map(([kind, label, category, keywords]) => Object.freeze({
  kind, label, category, keywords, version: 1, origin: 'original-svg', viewWidth: 240, viewHeight: 200,
  width: category === 'cabinets' ? 180 : 216, height: category === 'cabinets' ? 150 : 180,
  defaultFill: isometricMaterials[kind].front,
  contact: ['isoCircuitBreaker', 'isoDisconnector', 'isoEarthingSwitch'].includes(kind)
})));
export const isometricSymbolMap = new Map(isometricSymbols.map(symbol => [symbol.kind, symbol]));
