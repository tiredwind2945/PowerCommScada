import {createElement, createScene, validateScene} from './model.mjs';
import {builtInComponents} from './components.mjs';

// These are editable Scene v1 starter packs. Navigation is local to the pack;
// readings remain unbound and the schematic never claims a live operating state.
const freeze = value => {
  if (value && typeof value === 'object') { Object.values(value).forEach(freeze); Object.freeze(value); }
  return value;
};
export const screenTemplatePacks = freeze([
  {id: 'auxiliary', label: '辅控系统', description: '首页、六类辅控分图和设备监控图，共 8 幅可编辑画面。',
    defaultName: '辅控系统', pages: [
      {key: 'home', name: '首页', description: '站区辅控总览与子模块导航'},
      {key: 'environment', name: '环境监测', description: '设备间温湿度、气体与水浸监视'},
      {key: 'fire', name: '消防监视', description: '消防分区、探测器与主机只读监视'},
      {key: 'security', name: '安防监视', description: '周界、门磁与摄像机监视点'},
      {key: 'ventilation', name: '通风空调', description: '通风、除湿与加热设备工艺图'},
      {key: 'drainage', name: '排水监控', description: '集水井、双泵及水位监视图'},
      {key: 'power', name: '交直流电源', description: 'UPS 路径、直流支路与电池监视'},
      {key: 'equipment', name: '设备监控', description: '主变、开关与二次通信监视'},
    ]},
  {id: 'central', label: '集控系统', description: '站群首页、110 kV / 10 kV 接线图和站点监控，共 4 幅可编辑画面。',
    defaultName: '集控系统', pages: [
      {key: 'home', name: '首页', description: '站群站点导航与监视总览'},
      {key: 'hv110', name: '110 kV 一次接线图', description: '双母线、两回进线与两台主变示意'},
      {key: 'mv10', name: '10 kV 配电接线图', description: '分段母线、母联与四回配电出线'},
      {key: 'station', name: '站点监控', description: '站点运行、主变与二次通信监视'},
    ]},
]);

const colors = {ink: '#0f172a', muted: '#64748b', line: '#64748b', pale: '#f8fafc', border: '#dbe3ed',
  navy: '#172b46', accent: '#2563eb', white: '#ffffff'};
const id = (value, maximum) => typeof value === 'string'
  && new RegExp(`^[A-Za-z0-9][A-Za-z0-9._:-]{0,${maximum - 1}}$`).test(value);
const components = new Map(builtInComponents.map(component => [component.id, component]));

function painter(scene) {
  const add = (kind, x, y, width, height, extra = {}) => {
    const element = {...createElement(kind, x, y), width, height, layer: scene.elements.length,
      stroke: colors.line, ...extra};
    scene.elements.push(element);
    return element;
  };
  const text = (x, y, width, height, value, extra = {}) => {
    const lines = value.split('\n'), lineHeight = height / lines.length;
    const groupId = lines.length > 1 ? extra.groupId ?? createElement('rectangle').id : undefined;
    const elements = lines.map((line, index) => add('text', x, y + index * lineHeight, width, lineHeight,
      {text: line, stroke: colors.ink, ...(groupId ? {groupId} : {}), ...extra}));
    return elements[0];
  };
  const box = (x, y, width, height, extra = {}) => add('rectangle', x, y, width, height,
    {fill: colors.white, stroke: colors.border, strokeWidth: 1, ...extra});
  const line = (x, y, dx, dy, extra = {}) => add('wire', x, y, Math.max(1, Math.abs(dx)), Math.max(1, Math.abs(dy)),
    {points: [{x: 0, y: 0}, {x: dx, y: dy}], strokeWidth: 2, ...extra});
  const slot = (key, label, property = 'value', unit = '', decimals = 1) => ({key, label, property, unit, decimals});
  const metric = (x, y, width, key, label, unit = '', decimals = 1) => {
    box(x, y, width, 88, {fill: colors.pale});
    text(x + 16, y + 10, width - 32, 24, label, {stroke: colors.muted});
    add('value', x + 14, y + 39, width - 28, 40,
      {text: unit ? `— ${unit}` : '—', bindingSlot: slot(key, label, 'value', unit, decimals)});
  };
  const state = (x, y, width, key, label) => {
    box(x, y, width, 78, {fill: colors.pale});
    text(x + 14, y + 8, width - 28, 24, label, {stroke: colors.muted});
    add('indicator', x + 16, y + 44, 16, 16, {fill: '#e2e8f0', stroke: '#94a3b8',
      bindingSlot: slot(key, label, 'state', '', 0)});
    text(x + 46, y + 35, width - 60, 32, '待绑定', {bindingSlot: slot(key, label, 'state', '', 0)});
  };
  const device = (kind, x, y, key, label, width = 148) => {
    box(x, y, width, 174, {fill: colors.pale});
    const bindingSlot = slot(key, label, 'state', '', 0);
    add(kind, x + (width - 84) / 2, y + 15, 84, 76,
      {fill: '#e2e8f0', stroke: colors.muted, bindingSlot: {...bindingSlot}});
    text(x + 10, y + 99, width - 20, 27, label);
    text(x + 10, y + 133, width - 20, 28, '待绑定', {stroke: colors.muted, bindingSlot: {...bindingSlot}});
  };
  const component = (componentId, x, y, prefix, maximumWidth, maximumHeight) => {
    const template = components.get(componentId);
    if (!template) throw new RangeError('未知内置监视组件');
    const scale = Math.min(1, maximumWidth / template.width, maximumHeight / template.height);
    const groupId = createElement('rectangle').id;
    for (const original of template.elements) {
      const fields = structuredClone(original);
      delete fields.id; delete fields.layer;
      if (fields.bindingSlot) fields.bindingSlot.key = `${prefix}-${fields.bindingSlot.key}`;
      if (fields.points) fields.points = fields.points.map(point => ({x: point.x * scale, y: point.y * scale}));
      add(original.kind, x + original.x * scale, y + original.y * scale, original.width * scale, original.height * scale,
        {...fields, x: x + original.x * scale, y: y + original.y * scale,
          width: Math.max(1, original.width * scale), height: Math.max(1, original.height * scale), groupId});
    }
  };
  const button = (x, y, width, height, label, target, active = false) => {
    const groupId = createElement('rectangle').id;
    box(x, y, width, height, {fill: active ? '#e8effc' : colors.white,
      stroke: active ? '#93b4ed' : colors.border, groupId, linkScreenId: target});
    text(x + 12, y + 5, width - 24, height - 10, label,
      {stroke: active ? '#1d4ed8' : colors.ink, groupId, linkScreenId: target});
  };
  return {add, text, box, line, metric, state, device, component, button, slot};
}

function frame(scene, pack, page, screenIds, name) {
  const p = painter(scene);
  p.box(0, 0, 1600, 102, {fill: colors.navy, stroke: 'none', strokeWidth: 0});
  p.text(40, 17, 1010, 44, `${name} / ${page.name}`, {stroke: '#ffffff'});
  p.text(40, 64, 1110, 24, page.description, {stroke: '#bdcbe0'});
  p.box(1325, 27, 235, 40, {fill: '#253e5e', stroke: '#415575'});
  p.text(1338, 33, 209, 28, '模板画面 · 点位待绑定', {stroke: '#dbe7f8'});
  const gap = 10, tabWidth = (1520 - (pack.pages.length - 1) * gap) / pack.pages.length;
  pack.pages.forEach((item, index) => p.button(40 + index * (tabWidth + gap), 118, tabWidth, 44,
    item.key === 'home' ? page.key === 'home' ? '首页' : '返回首页' : item.name,
    screenIds[item.key], item.key === page.key));
  p.line(40, 901, 1520, 0, {stroke: '#dbe3ed', strokeWidth: 1});
  p.text(40, 915, 1520, 26,
    '静态工程模板 · 量测与状态待绑定 · 连线及设备位置为示意，不表示现场带电或运行状态', {stroke: colors.muted});
  return p;
}

function auxiliaryHome(p, pack, ids) {
  p.text(40, 187, 1150, 34, '站区辅控 / 子模块总览');
  const icons = ['scClimateSensor', 'scFirePanel', 'scCamera', 'scFan', 'scPump', 'scRectifier', 'scProtectionIed'];
  pack.pages.slice(1).forEach((page, index) => {
    const x = 40 + index % 4 * 386, y = 242 + Math.floor(index / 4) * 226;
    p.box(x, y, 356, 204);
    p.add(icons[index], x + 18, y + 22, 90, 84, {fill: '#e2e8f0', stroke: colors.muted});
    p.text(x + 124, y + 27, 214, 33, page.name);
    p.text(x + 124, y + 76, 214, 29, '状态待绑定', {stroke: colors.muted,
      bindingSlot: p.slot(`summary-${page.key}`, `${page.name}汇总状态`, 'state', '', 0)});
    p.button(x + 18, y + 140, 320, 42, '进入分图  →', ids[page.key]);
  });
  p.box(1198, 468, 356, 204, {fill: '#eef3f9'});
  p.text(1220, 491, 312, 34, '设备与数据来源');
  p.add('scGateway', 1226, 542, 78, 70, {fill: '#e2e8f0'});
  p.text(1322, 545, 208, 30, '采集通信状态');
  p.text(1322, 584, 208, 30, '待绑定', {stroke: colors.muted,
    bindingSlot: p.slot('source-comms', '采集通信状态', 'state', '', 0)});
  p.metric(40, 717, 356, 'active-alarm-count', '当前告警数', '条', 0);
  p.metric(426, 717, 356, 'unacknowledged-count', '未确认告警数', '条', 0);
  p.state(812, 717, 356, 'site-comms', '站区通信汇总');
  p.text(40, 833, 1500, 27, '在分图中配置实际设备名称、位置与点位；汇总状态和告警数使用各自的服务端来源。', {stroke: colors.muted});
}

function floorplan(p, title) {
  p.box(40, 206, 864, 656);
  p.text(62, 222, 820, 34, title);
  const rooms = [['主变室', 66, 282, 380, 230], ['配电室', 466, 282, 408, 230],
    ['电池室', 66, 538, 380, 294], ['控制室', 466, 538, 408, 294]];
  for (const [label, x, y, width, height] of rooms) {
    p.box(x, y, width, height, {fill: '#f8fafc', stroke: '#b8c7d9'});
    p.text(x + 15, y + 12, width - 30, 26, label, {stroke: '#64748b'});
  }
}

function environment(p) {
  floorplan(p, '设备间环境监测布置');
  const sensors = [
    ['scClimateSensor', 98, 337, 'transformer-temp', '主变室温度', '°C'],
    ['scSf6Sensor', 510, 337, 'switchgear-sf6', '配电室 SF₆', 'ppm'],
    ['scHydrogenSensor', 98, 618, 'battery-hydrogen', '电池室氢气', 'ppm'],
    ['scClimateSensor', 510, 618, 'control-humidity', '控制室湿度', '%'],
  ];
  for (const [kind, x, y, key, label, unit] of sensors) {
    p.add(kind, x, y, 84, 76, {fill: '#e2e8f0', bindingSlot: p.slot(key, label, 'value', unit, 1)});
    p.text(x + 111, y + 9, 195, 28, label);
    p.add('value', x + 109, y + 47, 195, 39, {text: `— ${unit}`, bindingSlot: p.slot(key, label, 'value', unit, 1)});
  }
  p.component('component-room-environment', 936, 206, 'room', 624, 370);
  p.metric(936, 596, 298, 'outdoor-temperature', '室外温度', '°C');
  p.metric(1254, 596, 298, 'outdoor-humidity', '室外湿度', '%');
  p.state(936, 711, 298, 'cable-water-leak', '电缆沟水浸');
  p.state(1254, 711, 298, 'gas-sensor-comms', '气体探头通信');
  p.text(952, 822, 584, 28, '位置仅为布置示意 · 阈值在告警规则中配置', {stroke: colors.muted});
}

function fire(p) {
  floorplan(p, '消防分区与探测器布置');
  [['scSmokeDetector', 110, 345, 'zone1-smoke', '主变室烟感'],
    ['scHeatDetector', 518, 345, 'zone2-heat', '配电室温感'],
    ['scAspiratingDetector', 110, 616, 'zone3-smoke', '电池室吸气烟感'],
    ['scManualCallPoint', 518, 616, 'zone4-call', '控制室手报']].forEach(([kind, x, y, key, label]) =>
    p.device(kind, x, y, key, label, 250));
  p.component('component-fire-zone-monitor', 948, 206, 'fire', 600, 370);
  p.device('scFirePanel', 948, 603, 'panel-power', '消防主机电源', 282);
  p.device('scSounderBeacon', 1250, 603, 'sounder-status', '声光设备状态', 282);
  p.text(950, 817, 594, 35, '消防画面只读监视 · 不包含复位或联动执行按钮', {stroke: colors.muted});
}

function security(p) {
  p.box(40, 206, 1050, 650);
  p.text(62, 222, 1005, 34, '站区安防 / 周界与建筑布置');
  p.box(87, 299, 952, 488, {fill: '#f8fafc', stroke: '#94a3b8', strokeWidth: 2});
  p.box(236, 421, 266, 244, {fill: '#eef3f9', stroke: '#b8c7d9'});
  p.box(615, 421, 266, 244, {fill: '#eef3f9', stroke: '#b8c7d9'});
  p.text(280, 438, 180, 28, '控制楼'); p.text(660, 438, 180, 28, '配电楼');
  for (const [kind, x, y, key, label] of [
    ['scCamera', 125, 340, 'camera-west', '西侧摄像机'], ['scCamera', 855, 340, 'camera-east', '东侧摄像机'],
    ['scDoorContact', 285, 493, 'control-door', '控制楼门磁'], ['scCardReader', 665, 493, 'building-reader', '读卡器通信'],
    ['scFenceDetector', 125, 584, 'fence-west', '西侧围栏'], ['scInfraredBeam', 855, 584, 'beam-east', '东侧红外对射'],
  ]) p.device(kind, x, y, key, label, 148);
  p.text(406, 735, 365, 32, '站区入口 / 位置可编辑', {stroke: colors.muted});
  p.box(1120, 206, 440, 650);
  p.text(1144, 225, 392, 34, '独立安防信号');
  p.state(1144, 291, 392, 'security-summary', '安防汇总状态');
  p.state(1144, 389, 392, 'security-comms', '安防系统通信');
  p.state(1144, 487, 392, 'panic-button', '紧急报警按钮');
  p.state(1144, 585, 392, 'motion-detector', '室内移动探测器');
  p.text(1144, 721, 392, 76, '摄像机图元表示监视点；\n模板不内置视频源和门禁操作。', {stroke: colors.muted});
}

function ventilation(p) {
  p.box(40, 206, 898, 652);
  p.text(62, 224, 846, 34, '设备间通风与温湿度调节');
  p.text(64, 307, 180, 32, '室外新风');
  p.line(78, 437, 808, 0, {stroke: '#94a3b8', strokeWidth: 4});
  for (const [kind, x, key, label] of [
    ['scDamper', 80, 'intake-damper', '新风风阀'], ['scAirFilter', 276, 'intake-filter', '过滤器状态'],
    ['scFan', 472, 'intake-fan', '送风机运行'], ['scHeatExchanger', 668, 'conditioner', '空调机组状态'],
  ]) p.device(kind, x, 365, key, label, 164);
  p.text(692, 570, 193, 32, '设备间送风');
  p.device('scDehumidifier', 78, 635, 'room-dehumidifier', '除湿机运行', 250);
  p.device('scHeater', 360, 635, 'room-heater', '加热器运行', 250);
  p.metric(640, 659, 260, 'room-temperature', '设备间温度', '°C');
  p.component('component-ventilation-process', 976, 206, 'hvac', 580, 400);
  p.metric(976, 638, 272, 'inlet-temperature', '送风温度', '°C');
  p.metric(1274, 638, 272, 'air-volume', '送风流量', 'm³/h', 0);
  p.text(984, 781, 554, 47, '工艺连线仅作示意 · 运行及阀位各自绑定', {stroke: colors.muted});
}

function drainage(p) {
  p.box(40, 206, 1035, 650);
  p.text(62, 224, 989, 34, '集水井双泵排水 / 工艺监视');
  p.box(86, 326, 366, 408, {fill: '#f1f5f9', stroke: '#94a3b8', strokeWidth: 2});
  p.text(110, 344, 318, 33, '集水井');
  p.line(112, 680, 312, 0, {stroke: '#b6c6d8', strokeWidth: 3});
  p.text(113, 624, 312, 27, '水位占位 · 不表示实际水位', {stroke: colors.muted});
  p.metric(109, 407, 318, 'sump-level', '集水井液位', 'm', 2);
  p.state(109, 516, 318, 'high-water', '高水位信号');
  p.line(452, 444, 154, 0, {stroke: '#94a3b8', strokeWidth: 3});
  p.line(452, 650, 154, 0, {stroke: '#94a3b8', strokeWidth: 3});
  p.device('scPump', 605, 362, 'pump-1-running', '1 号泵运行', 177);
  p.device('scPump', 605, 568, 'pump-2-running', '2 号泵运行', 177);
  p.device('scValve', 828, 362, 'valve-1-position', '1 号阀门位置', 177);
  p.device('scValve', 828, 568, 'valve-2-position', '2 号阀门位置', 177);
  p.line(782, 444, 46, 0); p.line(782, 650, 46, 0);
  p.text(827, 779, 200, 32, '排水出口');
  p.box(1106, 206, 454, 650);
  p.text(1130, 225, 406, 34, '量测与设备状态');
  p.metric(1130, 285, 406, 'pump-1-current', '1 号泵电流', 'A');
  p.metric(1130, 394, 406, 'pump-2-current', '2 号泵电流', 'A');
  p.state(1130, 511, 406, 'pump-1-fault', '1 号泵故障状态');
  p.state(1130, 609, 406, 'pump-2-fault', '2 号泵故障状态');
  p.text(1130, 746, 406, 59, '泵、阀、水位独立监视；\n模板不配置启停或自动轮换。', {stroke: colors.muted});
}

function power(p) {
  p.component('component-ups-power-path', 40, 206, 'ups', 736, 440);
  p.component('component-dc-feeder-monitor', 846, 206, 'dc', 712, 440);
  p.box(40, 666, 720, 208);
  p.text(62, 680, 676, 30, '蓄电池监视 / 单体与组量测');
  for (let index = 0; index < 4; index++) {
    const x = 62 + index % 2 * 173, y = 721 + Math.floor(index / 2) * 76;
    p.box(x, y, 156, 65, {fill: colors.pale});
    p.add('scBatteryCell', x + 8, y + 14, 30, 30, {fill: '#e2e8f0'});
    p.text(x + 44, y + 5, 103, 23, `${index + 1} 号单体`);
    p.add('value', x + 43, y + 31, 104, 30, {text: '— V',
      bindingSlot: p.slot(`cells-cell-${index + 1}`, `${index + 1} 号单体电压`, 'value', 'V', 3)});
  }
  for (const [index, key, label, unit] of [
    [0, 'cells-battery-voltage', '电池组总电压', 'V'], [1, 'cells-battery-temperature', '电池间温度', '°C'],
  ]) {
    const y = 721 + index * 76;
    p.box(418, y, 320, 65, {fill: colors.pale});
    p.text(432, y + 5, 292, 23, label, {stroke: colors.muted});
    p.add('value', 432, y + 31, 292, 30, {text: `— ${unit}`, bindingSlot: p.slot(key, label, 'value', unit, 1)});
  }
  p.state(846, 677, 335, 'ac-incoming', '交流进线状态');
  p.state(1211, 677, 335, 'ac-transfer', '交流切换装置状态');
  p.metric(846, 774, 335, 'ac-voltage', '交流进线电压', 'V');
  p.metric(1211, 774, 335, 'ac-frequency', '交流频率', 'Hz', 2);
  p.text(40, 877, 1518, 20, '单体、组电压和温度独立绑定；不从单体或接点推算总电压和母线带电。', {stroke: colors.muted});
}

function equipment(p) {
  p.component('component-transformer-detail', 40, 206, 'transformer', 728, 402);
  p.component('component-breaker-detail', 844, 206, 'breaker', 712, 402);
  p.component('component-secondary-network', 40, 643, 'network', 738, 230);
  p.box(844, 643, 712, 230);
  p.text(866, 661, 668, 33, '设备辅助状态');
  p.state(866, 720, 318, 'equipment-oil-leak', '主变漏油探测');
  p.state(1204, 720, 330, 'equipment-cooling', '冷却系统状态');
  p.text(866, 824, 668, 27, '每个监视组件可独立移动、编辑及配置绑定槽。', {stroke: colors.muted});
}

function centralHome(p, ids) {
  p.text(40, 188, 1450, 34, '站群总览 / 点击站点进入画面');
  p.box(40, 246, 1050, 614);
  p.box(432, 288, 268, 103, {fill: '#eaf0f9'});
  p.add('scServer', 450, 303, 70, 66, {fill: '#e2e8f0'});
  p.text(535, 308, 143, 32, '集控中心');
  p.text(535, 349, 143, 24, '通信待绑定', {stroke: colors.muted,
    bindingSlot: p.slot('center-comms', '中心通信状态', 'state', '', 0)});
  p.line(566, 391, 0, 65, {stroke: '#94a3b8'});
  p.line(220, 456, 690, 0, {stroke: '#94a3b8'});
  for (let index = 0; index < 3; index++) {
    const x = 68 + index * 338, center = x + 152;
    p.line(center, 456, 0, 35, {stroke: '#94a3b8'});
    p.box(x, 491, 306, 325);
    p.text(x + 20, 505, 266, 34, ['北区站', '中心站', '南区站'][index]);
    p.add('isoPowerTransformer', x + 18, 562, 115, 96, {fill: '#dbe5f1'});
    p.text(x + 151, 568, 138, 27, '站点通信');
    p.text(x + 151, 606, 138, 32, '待绑定', {stroke: colors.muted,
      bindingSlot: p.slot(`station-${index + 1}-comms`, `${index + 1} 号站通信`, 'state', '', 0)});
    p.button(x + 18, 677, 270, 43, '一次接线图  →', ids.hv110);
    p.button(x + 18, 743, 270, 43, '站点监控  →', ids.station);
  }
  p.box(1120, 246, 440, 614);
  p.text(1144, 265, 392, 34, '站群监视摘要');
  p.metric(1144, 331, 392, 'group-active-alarms', '当前告警数', '条', 0);
  p.metric(1144, 444, 392, 'group-load', '站群有功负荷', 'MW', 2);
  p.state(1144, 557, 392, 'group-comms', '站群通信汇总');
  p.button(1144, 665, 392, 44, '10 kV 配电接线图  →', ids.mv10);
  p.text(1144, 748, 392, 64, '三个站点为布局占位，\n接线图和监控图共用一组示例分图。', {stroke: colors.muted});
}

function electrical(p, ids, highVoltage) {
  const voltage = highVoltage ? '110 kV' : '10 kV';
  p.box(40, 206, 1110, 666);
  p.text(62, 221, 1048, 34, `${voltage} ${highVoltage ? '双母线 / 两回进线 / 两台主变' : '单母线分段 / 母联 / 四回出线'}`);
  if (highVoltage) p.add('busbar', 150, 358, 840, 8, {stroke: '#475569', strokeWidth: 6});
  else {
    p.add('busbar', 150, 358, 370, 8, {stroke: '#475569', strokeWidth: 6});
    p.add('busbar', 650, 358, 340, 8, {stroke: '#475569', strokeWidth: 6});
    p.text(167, 315, 250, 28, 'Ⅰ段母线', {stroke: colors.muted});
  }
  p.text(997, 344, 130, 30, highVoltage ? 'Ⅰ段母线' : 'Ⅱ段母线', {stroke: colors.muted});
  if (highVoltage) {
    p.add('busbar', 150, 413, 840, 8, {stroke: '#475569', strokeWidth: 6});
    p.text(997, 399, 130, 30, 'Ⅱ段母线', {stroke: colors.muted});
    for (let index = 0; index < 2; index++) {
      const x = 310 + index * 530;
      p.text(x - 95, 277, 190, 29, `${index + 1} 号 110 kV 进线`);
      p.line(x, 306, 0, 2);
      p.add('breaker', x - 14, 308, 28, 42,
        {bindingSlot: p.slot(`incoming-breaker-${index + 1}`, `${index + 1} 号 110 kV 进线开关`, 'state', '', 0)});
      p.line(x, 350, 0, 8);
      // Two bus selectors form a static branch; each has its own future state point.
      p.line(x - 70, 362, 0, 104); p.line(x + 70, 417, 0, 49);
      p.add('disconnector', x - 92, 466, 44, 56, {bindingSlot: p.slot(`bus1-selector-${index + 1}`, `${index + 1} 号Ⅰ母隔离`, 'state', '', 0)});
      p.add('disconnector', x + 48, 466, 44, 56, {bindingSlot: p.slot(`bus2-selector-${index + 1}`, `${index + 1} 号Ⅱ母隔离`, 'state', '', 0)});
      p.line(x - 70, 522, 0, 20); p.line(x + 70, 522, 0, 20);
      p.line(x - 70, 542, 140, 0); p.line(x, 542, 0, 24);
      p.add('breaker', x - 22, 566, 44, 62, {bindingSlot: p.slot(`hv-breaker-${index + 1}`, `${index + 1} 号主变高压开关`, 'state', '', 0)});
      p.text(x + 40, 582, 142, 27, `${index + 1}01 QF`);
      p.line(x, 628, 0, 25);
      p.add('transformer', x - 42, 653, 84, 99);
      p.text(x - 110, 773, 220, 30, `${index + 1} 号主变 / 110-10 kV`);
    }
    p.button(434, 822, 310, 34, '进入 10 kV 配电接线图  →', ids.mv10);
  } else {
    p.line(520, 362, 30, 0);
    p.add('breaker', 558, 332, 44, 60, {rotation: 90,
      bindingSlot: p.slot('bus-tie-position', '母联开关位置', 'state', '', 0)});
    p.line(610, 362, 40, 0);
    p.text(516, 405, 145, 28, '母联 QF');
    for (let index = 0; index < 4; index++) {
      const x = [225, 425, 745, 945][index];
      p.line(x, 362, 0, 50);
      p.add('disconnector', x - 22, 412, 44, 52, {bindingSlot: p.slot(`mv-isolator-${index + 1}`, `${index + 1} 号出线隔离`, 'state', '', 0)});
      p.line(x, 464, 0, 24);
      p.add('breaker', x - 22, 488, 44, 60, {bindingSlot: p.slot(`mv-breaker-${index + 1}`, `${index + 1} 号出线开关`, 'state', '', 0)});
      p.line(x, 548, 0, 53);
      p.add(index % 2 ? 'transformer' : 'motor', x - 36, 601, 72, 86);
      p.text(x - 100, 707, 200, 31, ['动力出线', '站用变', '辅机出线', '配电出线'][index]);
      p.add('value', x - 90, 748, 180, 38, {text: '— A', bindingSlot: p.slot(`mv-current-${index + 1}`, `${index + 1} 号出线电流`, 'value', 'A', 1)});
    }
    p.text(580, 294, 300, 28, '母联与线路位置待绑定', {stroke: colors.muted});
  }
  p.box(1180, 206, 380, 666);
  p.text(1204, 225, 332, 33, '独立量测 / 站点导航');
  p.metric(1204, 290, 332, highVoltage ? 'hv-voltage' : 'mv-voltage', '母线电压', 'kV', 2);
  p.metric(1204, 402, 332, highVoltage ? 'hv-current' : 'mv-current', '进线电流', 'A');
  p.metric(1204, 514, 332, highVoltage ? 'hv-power' : 'mv-power', '有功功率', 'MW', 2);
  p.state(1204, 626, 332, highVoltage ? 'hv-source' : 'mv-source', '量测来源通信');
  p.button(1204, 753, 332, 44, '站点监控  →', ids.station);
  p.text(1204, 820, 332, 27, '接线及容量按实际工程修改', {stroke: colors.muted});
}

function station(p) {
  p.component('component-station-monitor', 40, 206, 'station', 738, 386);
  p.component('component-transformer-detail', 846, 206, 'main-transformer', 708, 402);
  p.component('component-secondary-network', 40, 639, 'station-network', 740, 232);
  p.box(846, 639, 708, 232);
  p.text(868, 657, 664, 34, '站用设备监视');
  p.state(868, 713, 314, 'station-ac', '站用交流电源状态');
  p.state(1206, 713, 326, 'station-dc', '站用直流电源状态');
  p.text(868, 820, 664, 30, '设备监视组件的点位与站点归属分别配置。', {stroke: colors.muted});
}

/** Create a closed, independent set of editable configuration scenes. */
export function createScreenTemplatePack(projectId, homeScreenId, name, templateId) {
  const pack = screenTemplatePacks.find(item => item.id === templateId);
  if (!pack) throw new RangeError('未知系统画面模板');
  if (!id(projectId, 64)) throw new RangeError('工程 ID 格式不合法');
  if (!id(homeScreenId, 48)) throw new RangeError('模板首页 ID 需要 1～48 个合法字符');
  if (typeof name !== 'string' || !name.trim() || name.length > 96)
    throw new RangeError('模板名称需要 1～96 个字符');
  const screenIds = Object.fromEntries(pack.pages.map(page => [page.key,
    page.key === 'home' ? homeScreenId : `${homeScreenId}-${page.key}`]));
  const scenes = pack.pages.map(page => {
    const scene = {...createScene(projectId, screenIds[page.key], `${name.trim()} · ${page.name}`),
      width: 1600, height: 960, background: '#f3f6fa'};
    const p = frame(scene, pack, page, screenIds, name.trim());
    if (templateId === 'auxiliary') {
      const draw = {home: () => auxiliaryHome(p, pack, screenIds), environment: () => environment(p), fire: () => fire(p),
        security: () => security(p), ventilation: () => ventilation(p), drainage: () => drainage(p),
        power: () => power(p), equipment: () => equipment(p)};
      draw[page.key]();
    } else {
      const draw = {home: () => centralHome(p, screenIds), hv110: () => electrical(p, screenIds, true),
        mv10: () => electrical(p, screenIds, false), station: () => station(p)};
      draw[page.key]();
    }
    const errors = validateScene(scene);
    if (errors.length) throw new RangeError(`模板画面未通过校验：${errors.join('；')}`);
    return scene;
  });
  return {templateId, homeScreenId, scenes};
}
