import {connectPorts} from './wiring.mjs';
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
      {key: 'home', name: '首页', description: '全站运行、子系统与主设备总览，关键量测和异常摘要'},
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
const auxiliaryColors = {ink: '#e9f5ff', muted: '#a5c4e4', line: '#94a3b8', pale: '#0a2256', border: '#24579b',
  navy: '#07123b', accent: '#4ce0ff', white: '#081a49', background: '#020a35',
  selectedFill: '#126bce', selectedStroke: '#58dfff', selectedInk: '#ffffff', navigationInk: '#c1daf4', navigationFill: '#0a2256',
  navigationGradient: {direction: 'vertical', from: '#133d86', to: '#071747'},
  selectedGradient: {direction: 'vertical', from: '#168ff0', to: '#0b3e9b'}};
const id = (value, maximum) => typeof value === 'string'
  && new RegExp(`^[A-Za-z0-9][A-Za-z0-9._:-]{0,${maximum - 1}}$`).test(value);
const components = new Map(builtInComponents.map(component => [component.id, component]));

function painter(scene, palette = colors) {
  const add = (kind, x, y, width, height, extra = {}) => {
    const element = {...createElement(kind, x, y), width, height, layer: scene.elements.length,
      stroke: palette.line, ...extra};
    scene.elements.push(element);
    return element;
  };
  const text = (x, y, width, height, value, extra = {}) => {
    const lines = value.split('\n'), lineHeight = height / lines.length;
    const groupId = lines.length > 1 ? extra.groupId ?? createElement('rectangle').id : undefined;
    const elements = lines.map((line, index) => add('text', x, y + index * lineHeight, width, lineHeight,
      {text: line, stroke: palette.ink, ...(groupId ? {groupId} : {}), ...extra}));
    return elements[0];
  };
  const box = (x, y, width, height, extra = {}) => add('rectangle', x, y, width, height,
    {fill: palette.white, stroke: palette.border, strokeWidth: 1, ...extra});
  const line = (x, y, dx, dy, extra = {}) => add('wire', x, y, Math.max(1, Math.abs(dx)), Math.max(1, Math.abs(dy)),
    {points: [{x: 0, y: 0}, {x: dx, y: dy}], strokeWidth: 2, ...extra});
  const slot = (key, label, property = 'value', unit = '', decimals = 1) => ({key, label, property, unit, decimals});
  const metric = (x, y, width, key, label, unit = '', decimals = 1) => {
    box(x, y, width, 88, {fill: palette.pale});
    text(x + 16, y + 10, width - 32, 24, label, {stroke: palette.muted});
    add('value', x + 14, y + 39, width - 28, 40,
      {text: unit ? `— ${unit}` : '—', bindingSlot: slot(key, label, 'value', unit, decimals)});
  };
  const state = (x, y, width, key, label) => {
    box(x, y, width, 78, {fill: palette.pale});
    text(x + 14, y + 8, width - 28, 24, label, {stroke: palette.muted});
    add('indicator', x + 16, y + 44, 16, 16, {fill: '#e2e8f0', stroke: '#94a3b8',
      bindingSlot: slot(key, label, 'state', '', 0)});
    text(x + 46, y + 35, width - 60, 32, '待绑定', {bindingSlot: slot(key, label, 'state', '', 0)});
  };
  const device = (kind, x, y, key, label, width = 148) => {
    box(x, y, width, 174, {fill: palette.pale});
    const bindingSlot = slot(key, label, 'state', '', 0);
    add(kind, x + (width - 84) / 2, y + 15, 84, 76,
      {fill: '#e2e8f0', stroke: colors.muted, bindingSlot: {...bindingSlot}});
    text(x + 10, y + 99, width - 20, 27, label);
    text(x + 10, y + 133, width - 20, 28, '待绑定', {stroke: palette.muted, bindingSlot: {...bindingSlot}});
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
  const button = (x, y, width, height, label, target, active = false, groupId = createElement('rectangle').id) => {
    const gradient = active ? palette.selectedGradient : palette.navigationGradient;
    box(x, y, width, height, {fill: active ? palette.selectedFill ?? '#e8effc' : palette.navigationFill ?? palette.white,
      stroke: active ? palette.selectedStroke ?? '#93b4ed' : palette.border,
      ...(gradient ? {fillGradient: {...gradient}} : {}), groupId, linkScreenId: target});
    text(x + 12, y + 5, width - 24, height - 10, label,
      {stroke: active ? palette.selectedInk ?? '#1d4ed8' : palette.navigationInk ?? palette.ink, groupId, linkScreenId: target});
  };
  return {add, text, box, line, metric, state, device, component, button, slot};
}

function auxiliaryStationHeading(name, defaultName) {
  const text = name === defaultName ? '站名待填写' : name;
  const characters = [...text];
  const units = characters.reduce((count, char) => count + (char.charCodeAt(0) > 255 ? 1 : .62), 0);
  const width = Math.max(180, Math.min(884, units * 24 + 12));
  const multiline = units > (width - 8) / 16;
  const midpoint = Math.ceil(characters.length / 2);
  return {width, extraHeight: multiline ? 24 : 0,
    text: multiline ? `${characters.slice(0, midpoint).join('')}\n${characters.slice(midpoint).join('')}` : text};
}

function frame(scene, pack, page, screenIds, name) {
  const p = painter(scene, pack.id === 'auxiliary' ? auxiliaryColors : colors);
  if (pack.id === 'auxiliary') {
    p.box(0, 0, scene.width, scene.height, {fill: auxiliaryColors.background, stroke: 'none', strokeWidth: 0,
      fillGradient: {direction: 'diagonal', from: '#071b52', to: '#010725'}});
    const title = page.key === 'home' ? '全站总览' : page.name;
    const station = auxiliaryStationHeading(name, pack.defaultName);
    const stationWidth = station.width, headerHeight = 56 + station.extraHeight, centerOffset = station.extraHeight / 2;
    const titleX = 88 + stationWidth + 44;
    p.add('polygon', 40, 12, 1520, headerHeight, {fill: '#071747', stroke: '#2776c1', strokeWidth: 1,
      fillGradient: {direction: 'vertical', from: '#174e98', to: '#05123e'},
      points: [{x: 12, y: 0}, {x: 1520, y: 0}, {x: 1520, y: headerHeight - 16},
        {x: 1504, y: headerHeight}, {x: 0, y: headerHeight}, {x: 0, y: 12}]});
    p.box(66, 12, 176, 2, {fill: '#8beaff', stroke: 'none', strokeWidth: 0,
      fillGradient: {direction: 'horizontal', from: '#c3f8ff', to: '#277cd3'}});
    for (let index = 0; index < 2; index++) p.add('polygon', 58 + index * 10, 27 + centerOffset, 6, 26,
      {fill: index ? '#3b82b6' : '#67e8f9', stroke: 'none', strokeWidth: 0,
        points: [{x: 6, y: 0}, {x: 6, y: 18}, {x: 0, y: 26}, {x: 0, y: 8}]});
    p.text(88, station.extraHeight ? 20 : 19, stationWidth, station.extraHeight ? 64 : 42, station.text, {stroke: '#edf8ff'});
    p.box(titleX - 20, 26 + centerOffset, 1, 28, {fill: '#3595d4', stroke: 'none', strokeWidth: 0});
    p.text(titleX, 21 + centerOffset, 178, 38, title, {stroke: '#7de5f2'});
    const connectorX = titleX + 206;
    p.box(connectorX, 39 + centerOffset, 1238 - connectorX, 1, {fill: '#174b8c', stroke: 'none', strokeWidth: 0,
      fillGradient: {direction: 'horizontal', from: '#2b82ca', to: '#102b62'}});
    p.box(1226, 38 + centerOffset, 12, 3, {fill: '#3c85a6', stroke: 'none', strokeWidth: 0});
    p.text(1254, 26 + centerOffset, 282, 28, '模板画面 · 点位待绑定', {stroke: '#9bb8cf'});
    p.box(1360, 66 + station.extraHeight, 172, 2, {fill: '#3c85a6', stroke: 'none', strokeWidth: 0});
    p.box(40, scene.height - 90, 1520, 1, {fill: '#24579b', stroke: 'none', strokeWidth: 0});
    const groupId = createElement('rectangle').id;
    scene.navigation = {placement: 'bottom', groupId};
    const gap = 10, tabWidth = (1520 - (pack.pages.length - 1) * gap) / pack.pages.length;
    pack.pages.forEach((item, index) => p.button(40 + index * (tabWidth + gap), scene.height - 88, tabWidth, 44,
      item.key === 'home' ? '全站总览' : item.name, screenIds[item.key], item.key === page.key, groupId));
    p.text(40, scene.height - 116, 1520, 24,
      '静态工程模板 · 量测与状态待绑定 · 连线及设备位置为示意，不表示现场带电或运行状态', {stroke: auxiliaryColors.muted});
    return p;
  }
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
  const c = auxiliaryColors;
  const status = (x, y, width, key, label, extra = {}) => p.text(x, y, width, 28, '待绑定',
    {stroke: c.muted, bindingSlot: p.slot(key, label, 'state', '', 0), ...extra});
  const readout = (x, y, width, height, key, label, property, unit, decimals, extra = {}) =>
    p.add(property === 'state' ? 'text' : 'value', x, y, width, height,
      {text: property === 'state' ? '待绑定' : `—${unit ? ` ${unit}` : ''}`, stroke: '#d3f4ff',
        bindingSlot: p.slot(key, label, property, unit, decimals), ...extra});

  for (const [index, key, label, unit] of [
    [0, 'active-alarm-count', '当前告警数', '条'],
    [1, 'unacknowledged-count', '未确认告警数', '条'],
    [2, 'abnormal-device-count', '异常设备数', '台'],
    [3, 'quality-issue-count', '品质异常点数', '点'],
  ]) {
    const x = 40 + index * 279;
    p.box(x, 84, 255, 80, {fill: '#104785', stroke: '#3b9bdf',
      fillGradient: {direction: 'diagonal', from: '#147ed5', to: '#092761'}});
    p.box(x + 16, 84, 68, 2, {fill: c.accent, stroke: 'none', strokeWidth: 0});
    p.text(x + 16, 94, 223, 25, label, {stroke: '#d1eaff'});
    readout(x + 14, 120, 225, 36, key, label, 'value', unit, 0);
  }

  p.box(1156, 84, 404, 80, {fillGradient: {direction: 'vertical', from: '#123c83', to: '#071842'}});
  for (const [index, key, label, unit] of [[0, 'site-temperature', '站区温度', '°C'], [1, 'site-humidity', '站区湿度', '%RH']]) {
    const x = 1172 + index * 194;
    p.text(x, 94, 178, 25, label, {stroke: c.muted});
    readout(x - 2, 122, 180, 34, key, label, 'value', unit, 1);
  }
  p.box(1356, 96, 1, 54, {fill: c.border, stroke: 'none', strokeWidth: 0});

  p.box(40, 180, 1520, 46, {fill: '#0b225c', stroke: '#2a5799',
    fillGradient: {direction: 'horizontal', from: '#112b6d', to: '#08163e'}});
  p.box(40, 180, 134, 46, {fill: '#1263b6', stroke: 'none', strokeWidth: 0,
    fillGradient: {direction: 'vertical', from: '#167ccf', to: '#0b397e'}});
  p.text(56, 186, 104, 34, '重点告警', {stroke: '#b9efff'});
  status(188, 190, 872, 'latest-alarm-summary', '越限 / 告警');
  p.box(1094, 192, 1, 22, {fill: '#315579', stroke: 'none', strokeWidth: 0});
  p.text(1116, 190, 140, 28, '主设备汇总', {stroke: c.muted});
  status(1270, 190, 268, 'summary-equipment', '设备监控汇总状态');

  p.text(40, 236, 850, 28, '子系统与主设备总览', {stroke: '#b6d9f0'});
  const cardWidth = (1520 - 48) / 3;
  const cards = [
    ...pack.pages.slice(1, 7).map((page, index) => ({name: page.name, target: ids[page.key],
      kind: ['isoBuilding', 'isoFireCabinet', 'isoCamera', 'isoCoolingFan', 'isoWaterPump', 'isoDcCharger'][index],
      stateKey: `summary-${page.key}`, stateLabel: `${page.name}汇总状态`,
      metric: [
        ['overview-environment-temperature', '重点区域温度', 'value', '°C', 1],
        ['overview-fire-alarm', '消防分区告警', 'state', '', 0],
        ['overview-security-alarm', '周界告警', 'state', '', 0],
        ['overview-ventilation-temperature', '送风温度', 'value', '°C', 1],
        ['overview-drainage-level', '集水井液位', 'value', 'm', 2],
        ['overview-power-dc-voltage', '直流母线电压', 'value', 'V', 1],
      ][index]})),
    {name: '主变设备', kind: 'isoPowerTransformer', target: ids.equipment,
      stateKey: 'primary-transformer', stateLabel: '主变状态',
      metric: ['primary-transformer-oil-temperature', '顶层油温', 'value', '°C', 1]},
    {name: '开关设备', kind: 'isoSwitchgear', target: ids.equipment,
      stateKey: 'primary-switchgear', stateLabel: '开关设备状态',
      metric: ['primary-switchgear-current', '线路电流', 'value', 'A', 1]},
    {name: '二次设备', kind: 'isoProtectionPanel', target: ids.equipment,
      stateKey: 'primary-secondary', stateLabel: '二次设备状态',
      metric: ['primary-secondary-time-sync', '时间同步状态', 'state', '', 0]},
  ];
  cards.forEach((card, index) => {
    const x = 40 + index % 3 * (cardWidth + 24), y = 272 + Math.floor(index / 3) * 204;
    const groupId = createElement('rectangle').id;
    p.box(x, y, cardWidth, 188, {fill: '#0a2462', stroke: '#2c80c5', strokeWidth: 1.1, groupId,
      fillGradient: {direction: 'vertical', from: '#104ba5', to: '#06133e'}});
    p.box(x + 8, y + 1, cardWidth - 16, 1, {fill: '#69c8ff', stroke: 'none', strokeWidth: 0, groupId,
      fillGradient: {direction: 'horizontal', from: '#83d6ff', to: '#2259a3'}});
    const bandWidth = 228, bandX = x + (cardWidth - bandWidth) / 2;
    p.add('polygon', bandX, y + 1, bandWidth, 32, {fill: '#1150a0', stroke: 'none', strokeWidth: 0, groupId,
      fillGradient: {direction: 'vertical', from: '#258ee1', to: '#103b8d'},
      points: [{x: 0, y: 0}, {x: bandWidth, y: 0}, {x: bandWidth - 18, y: 32}, {x: 18, y: 32}]});
    for (const [side, offset] of [[-1, -22], [1, bandWidth]]) p.add('polygon', bandX + offset, y + 1, 22, 32,
      {fill: '#194b98', stroke: 'none', strokeWidth: 0, groupId,
        fillGradient: {direction: 'vertical', from: '#246ac0', to: '#103279'},
        points: side === -1 ? [{x: 0, y: 0}, {x: 22, y: 0}, {x: 22, y: 32}, {x: 18, y: 32}]
          : [{x: 0, y: 0}, {x: 22, y: 0}, {x: 4, y: 32}, {x: 0, y: 32}]});
    const titleWidth = card.name.length * 22 + 12;
    p.text(x + (cardWidth - titleWidth) / 2, y, titleWidth, 38, card.name, {groupId, stroke: '#f0f9ff'});
    p.box(x + cardWidth / 2 - 42, y + 32, 84, 1, {fill: '#6bd8ff', stroke: 'none', strokeWidth: 0, groupId});
    for (const [offset, fill, from, to] of [[16, '#11388a', '#224eaa', '#10285f'],
      [8, '#2456b4', '#3978d0', '#184b9a'], [0, '#8cbee6', '#d3ecff', '#5899d0']]) {
      p.add('polygon', x + 22, y + 116 + offset, 178, 42, {fill, stroke: '#2867b6', strokeWidth: .7, groupId,
        fillGradient: {direction: 'vertical', from, to},
        points: [{x: 89, y: 0}, {x: 178, y: 21}, {x: 89, y: 42}, {x: 0, y: 21}]});
    }
    p.add(card.kind, x + 22, y + 30, 178, 148.33333333333334, {stroke: '#64748b', groupId});
    p.text(x + 222, y + 62, 128, 28, '状态', {stroke: c.muted, groupId});
    p.box(x + 362, y + 64, 104, 26, {fill: '#213f69', stroke: '#567da5', strokeWidth: .8, groupId,
      fillGradient: {direction: 'vertical', from: '#35547e', to: '#1a3057'}});
    status(x + 374, y + 65, 80, card.stateKey, card.stateLabel, {height: 24, groupId});
    p.box(x + 220, y + 98, cardWidth - 244, 1, {fill: '#245da4', stroke: 'none', strokeWidth: 0, groupId,
      fillGradient: {direction: 'horizontal', from: '#438dcd', to: '#143b78'}});
    const [key, label, property, unit, decimals] = card.metric;
    p.text(x + 222, y + 110, cardWidth - 246, 26, label, {stroke: c.muted, groupId});
    readout(x + 220, y + 138, cardWidth - 244, 38, key, label, property, unit, decimals, {groupId});
    // An independent final surface keeps the complete card navigable after its slots are bound.
    p.box(x, y, cardWidth, 188, {fill: 'none', stroke: 'none', strokeWidth: 0,
      text: card.name, linkScreenId: card.target, groupId});
  });

  const summaries = [
    ['采集与通信', [['source-comms', '采集通信状态'], ['site-comms', '站区通信汇总']]],
    ['事件与联动', [['latest-linkage-summary', '联动记录'], ['latest-device-fault-summary', '设备异常']]],
    ['品质与计算', [['quality-summary', '品质汇总'], ['derived-summary', '计算 / 汇总']]],
  ];
  summaries.forEach(([title, rows], index) => {
    const x = 40 + index * (cardWidth + 24);
    p.box(x, 884, cardWidth, 52, {fillGradient: {direction: 'vertical', from: '#103475', to: '#061540'}});
    p.text(x + 14, 894, 128, 32, title, {stroke: '#b6e7fb'});
    p.box(x + 148, 894, 1, 32, {fill: c.border, stroke: 'none', strokeWidth: 0});
    rows.forEach(([key, label], row) => {
      p.text(x + 162, 887 + row * 23, 142, 22, label, {stroke: c.muted});
      status(x + 312, 886 + row * 23, cardWidth - 326, key, label, {height: 24});
    });
  });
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
  const connect = (...ports) => {
    const path = connectPorts(...ports);
    p.add('wire', path.x, path.y, path.width, path.height, {...path, strokeWidth: 2});
  };
  const bus = (x, y, width) => p.add('busbar', x, y, width, 8, {stroke: '#475569', strokeWidth: 6});
  const first = bus(150, 358, highVoltage ? 840 : 370);
  const second = highVoltage ? bus(150, 413, 840) : bus(650, 358, 340);
  const tap = (bar, x, device) => connect(bar, (x - bar.x) / bar.width, device, 1);
  if (!highVoltage) p.text(167, 315, 250, 28, 'Ⅰ段母线', {stroke: colors.muted});
  p.text(997, 344, 130, 30, highVoltage ? 'Ⅰ段母线' : 'Ⅱ段母线', {stroke: colors.muted});
  if (highVoltage) {
    p.text(997, 399, 130, 30, 'Ⅱ段母线', {stroke: colors.muted});
    for (let index = 0; index < 2; index++) {
      const x = 310 + index * 530;
      p.text(x - 95, 277, 190, 29, `${index + 1} 号 110 kV 进线`);
      const incoming = p.add('breaker', x - 14, 308, 28, 42,
        {bindingSlot: p.slot(`incoming-breaker-${index + 1}`, `${index + 1} 号 110 kV 进线开关`, 'state', '', 0)});
      connect(incoming, 2, first, (x - first.x) / first.width);
      const left = p.add('disconnector', x - 92, 466, 44, 56, {bindingSlot: p.slot(`bus1-selector-${index + 1}`, `${index + 1} 号Ⅰ母隔离`, 'state', '', 0)});
      const right = p.add('disconnector', x + 48, 466, 44, 56, {bindingSlot: p.slot(`bus2-selector-${index + 1}`, `${index + 1} 号Ⅱ母隔离`, 'state', '', 0)});
      tap(first, x - 70, left);
      tap(second, x + 70, right);
      const tee = p.add('tieLine', x - 70, 530, 140, 24, {text: '', strokeWidth: 2});
      connect(left, 2, tee, 1);
      connect(right, 2, tee, 2);
      const breaker = p.add('breaker', x - 22, 566, 44, 62, {bindingSlot: p.slot(`hv-breaker-${index + 1}`, `${index + 1} 号主变高压开关`, 'state', '', 0)});
      p.text(x + 40, 582, 142, 27, `${index + 1}01 QF`);
      connect(tee, 3, breaker, 1);
      const transformer = p.add('transformer', x - 42, 653, 84, 99);
      connect(breaker, 2, transformer, 1);
      p.text(x - 110, 773, 220, 30, `${index + 1} 号主变 / 110-10 kV`);
    }
    p.button(434, 822, 310, 34, '进入 10 kV 配电接线图  →', ids.mv10);
  } else {
    const tie = p.add('breaker', 558, 332, 44, 60, {rotation: 90,
      bindingSlot: p.slot('bus-tie-position', '母联开关位置', 'state', '', 0)});
    connect(first, 1, tie, 2);
    connect(tie, 1, second, 0);
    p.text(516, 405, 145, 28, '母联 QF');
    for (let index = 0; index < 4; index++) {
      const x = [225, 425, 745, 945][index];
      const isolator = p.add('disconnector', x - 22, 412, 44, 52, {bindingSlot: p.slot(`mv-isolator-${index + 1}`, `${index + 1} 号出线隔离`, 'state', '', 0)});
      const breaker = p.add('breaker', x - 22, 488, 44, 60, {bindingSlot: p.slot(`mv-breaker-${index + 1}`, `${index + 1} 号出线开关`, 'state', '', 0)});
      const load = p.add(index % 2 ? 'transformer' : 'motor', x - 36, 601, 72, 86);
      tap(index < 2 ? first : second, x, isolator);
      connect(isolator, 2, breaker, 1);
      connect(breaker, 2, load, 1);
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

// Recolor only the static presentation of newly generated auxiliary pages.
// Device materials and any future source-state mapping keep their own semantics.
function applyAuxiliaryPalette(scene) {
  const textPaints = new Map([['#0f172a', auxiliaryColors.ink], ['#334155', auxiliaryColors.ink],
    ['#475569', '#bed1e5'], ['#64748b', auxiliaryColors.muted], ['#94a3b8', auxiliaryColors.muted]]);
  const surfaces = new Map([['#ffffff', auxiliaryColors.white], ['#f8fafc', auxiliaryColors.pale],
    ['#f3f6fa', auxiliaryColors.pale], ['#eef3f9', '#0d2e70'], ['#f1f5f9', '#102b62'],
    ['#eff6ff', '#0d326f'], ['#e8effc', auxiliaryColors.selectedFill]]);
  const borders = new Map([['#dbe3ed', auxiliaryColors.border], ['#e2e8f0', auxiliaryColors.border], ['#b8c7d9', '#2d537b'],
    ['#b6c6d8', '#3c6187'], ['#94a3b8', '#526d91']]);
  for (const element of scene.elements) {
    if (['text', 'value'].includes(element.kind)) element.stroke = textPaints.get(element.stroke) ?? element.stroke;
    if (['rectangle', 'roundRectangle'].includes(element.kind)) {
      element.fill = surfaces.get(element.fill) ?? element.fill;
      element.stroke = borders.get(element.stroke) ?? element.stroke;
      if (!element.fillGradient && element.width >= 100 && element.height >= 40
        && [auxiliaryColors.white, auxiliaryColors.pale, '#0d2e70', '#102b62', '#0d326f'].includes(element.fill)) {
        element.fillGradient = {direction: 'vertical', from: '#123c83', to: '#071842'};
      }
    }
    if (['wire', 'busbar', 'breaker', 'disconnector'].includes(element.kind)
      && ['#64748b', '#475569'].includes(element.stroke)) element.stroke = '#94a3b8';
  }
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
  const auxiliaryExtraHeight = templateId === 'auxiliary' ? auxiliaryStationHeading(name.trim(), pack.defaultName).extraHeight : 0;
  const scenes = pack.pages.map(page => {
    const scene = {...createScene(projectId, screenIds[page.key], `${name.trim()} · ${page.name}`),
      width: 1600, height: templateId === 'auxiliary' ? 1056 + auxiliaryExtraHeight : 960,
      background: templateId === 'auxiliary' ? auxiliaryColors.background : '#f3f6fa'};
    const p = frame(scene, pack, page, screenIds, name.trim());
    if (templateId === 'auxiliary') {
      const bodyStart = scene.elements.length;
      const draw = {home: () => auxiliaryHome(p, pack, screenIds), environment: () => environment(p), fire: () => fire(p),
        security: () => security(p), ventilation: () => ventilation(p), drainage: () => drainage(p),
        power: () => power(p), equipment: () => equipment(p)};
      draw[page.key]();
      for (const element of scene.elements.slice(bodyStart)) element.y += auxiliaryExtraHeight - (page.key === 'home' ? 0 : 124);
      applyAuxiliaryPalette(scene);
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
