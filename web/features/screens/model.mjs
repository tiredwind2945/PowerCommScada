import {validatePrimaryReferences} from './primary-references.mjs';
import {validateElectrical, portOf} from './electrical-model.mjs';
import {validatePanels, checkRemovedSources, remapDisplaySources} from './scene-composition.mjs';
import {validateDisplayRules} from './display-rules.mjs';
import {validateDrawingLayers} from './drawing-layers.mjs';
import {screenPointLimit, validateCollector} from './collector.mjs';
import {validateCadBackground} from './cad-background.mjs';
import {stationSymbols, stationSymbolMap} from './station/catalog.mjs';
import {stateMeanings, statusRoleKeys} from './state-config.mjs';
import { elementBounds } from './geometry.mjs';
import {remapWireAnchors, syncWireAnchors, validateWireAnchors} from './wire-anchors.mjs';
import {connectPorts} from './wiring.mjs';
import { drawiconCatalog } from './assets/drawicon-catalog.mjs';
import {isometricSymbols, isometricSymbolMap} from './isometric/catalog.mjs';
import {monitoringSymbols, monitoringSymbolMap, monitoringRangeKinds, monitoringZoneKinds} from './monitoring-catalog.mjs';

// Scene v1 is shared by the editor and read-only monitoring renderer.
// It contains configuration only: no control command, executable expression, or URL.
export const kinds = Object.freeze([
  ['rectangle', '矩形'], ['ellipse', '椭圆'], ['text', '文字'], ['value', '数值'],
  ['breaker', '断路器'], ['disconnector', '隔离开关'], ['transformer', '变压器'],
  ['earthingSwitch', '接地开关'], ['loadSwitch', '负荷开关'], ['fuse', '熔断器'],
  ['currentTransformer', '电流互感器'], ['voltageTransformer', '电压互感器'],
  ['threeWindingTransformer', '三绕组变压器'], ['capacitor', '电容器'], ['reactor', '电抗器'],
  ['surgeArrester', '避雷器'], ['battery', '蓄电池'], ['acSource', '交流电源'],
  ['dcSource', '直流电源'], ['relay', '保护继电器'], ['terminal', '连接端子'], ['junction', '分支节点'],
  ['busbar', '母线'], ['ground', '接地'], ['generator', '发电机'], ['motor', '电动机'],
  ['indicator', '状态灯'], ['wire', '连线'], ['image', '图片'],
  ['bar', '量程条'], ['gauge', '环形仪表'], ['trend', '实时小趋势'],
  ...drawiconCatalog.symbols.map(({kind, label}) => [kind, label]),
  ...isometricSymbols.map(({kind, label}) => [kind, `立体 · ${label}`]),
  ...monitoringSymbols.map(({kind, label}) => [kind, label]),
  ...stationSymbols.map(({kind, label}) => [kind, label]),
].map(([kind, label]) => Object.freeze({kind, label})));

const idPattern = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/;
const colorPattern = /^#[0-9a-fA-F]{6}$/;
const kindSet = new Set(kinds.map(item => item.kind));
// Electrical geometry and terminals are built-in assets, never scene-supplied SVG or code.
const drawiconSizes = new Map(drawiconCatalog.symbols.map(({kind, defaultSize}) =>
  [kind, [defaultSize.width, defaultSize.height]]));
const own = (object, key) => Object.hasOwn(object, key);
const clone = value => structuredClone(value);
let idCounter = 0;
const uniqueId = prefix => `${prefix}-${globalThis.crypto?.randomUUID?.() ?? `${Date.now().toString(36)}-${(++idCounter).toString(36)}`}`;
const isObject = value => value !== null && typeof value === 'object' && !Array.isArray(value);
const inRange = (value, min, max, integer = false) => typeof value === 'number' && Number.isFinite(value)
  && value >= min && value <= max && (!integer || Number.isInteger(value));
const isColor = (value, none = false) => typeof value === 'string' && (colorPattern.test(value) || (none && value === 'none'));
const isText = (value, max, min = 0) => typeof value === 'string' && value.length >= min && value.length <= max;

function rasterDimensionsValid(data, png) {
  const bigEndian = (at, size) => {
    let value = 0;
    for (let index = 0; index < size; index++) value = value * 256 + data.charCodeAt(at + index);
    return value;
  };
  const allowed = (width, height) => width > 0 && height > 0 && width <= 4096 && height <= 4096
    && width * height <= 16 * 1024 * 1024;
  if (png) return data.length >= 33 && bigEndian(8, 4) === 13 && allowed(bigEndian(16, 4), bigEndian(20, 4));
  // Match the server's bounded JPEG frame-header walk without decompressing pixels.
  let at = 2;
  while (at + 4 <= data.length) {
    if (data.charCodeAt(at++) !== 0xff) return false;
    while (at < data.length && data.charCodeAt(at) === 0xff) at++;
    if (at >= data.length) return false;
    const marker = data.charCodeAt(at++);
    if ([0xd9, 0xda, 0x00].includes(marker)) return false;
    if (marker === 0x01 || (marker >= 0xd0 && marker <= 0xd7)) continue;
    if (at + 2 > data.length) return false;
    const length = bigEndian(at, 2);
    if (length < 2 || at + length > data.length) return false;
    if ((marker >= 0xc0 && marker <= 0xc3) || (marker >= 0xc5 && marker <= 0xc7)
      || (marker >= 0xc9 && marker <= 0xcb) || (marker >= 0xcd && marker <= 0xcf))
      return length >= 8 && allowed(bigEndian(at + 5, 2), bigEndian(at + 3, 2));
    at += length;
  }
  return false;
}

export function createElement(kind, x = 100, y = 100) {
  if (!kindSet.has(kind)) throw new RangeError('未知图元类型');
  const sizes = {text: [180, 32], value: [150, 48], breaker: [44, 64], disconnector: [44, 64],
    earthingSwitch: [44, 64], loadSwitch: [44, 64], fuse: [44, 64],
    currentTransformer: [72, 88], voltageTransformer: [72, 88], threeWindingTransformer: [92, 104],
    capacitor: [56, 80], reactor: [56, 80], surgeArrester: [56, 80],
    battery: [64, 72], acSource: [64, 72], dcSource: [64, 72], relay: [68, 76], terminal: [32, 32],
    transformer: [72, 92], busbar: [340, 8], junction: [10, 10], ground: [44, 52], generator: [64, 64],
    motor: [64, 64], indicator: [32, 32], wire: [120, 80], image: [180, 120],
    bar: [190, 72], gauge: [140, 140], trend: [240, 110]};
  const iso = isometricSymbolMap.get(kind), monitoring = monitoringSymbolMap.get(kind), station = stationSymbolMap.get(kind);
  const [width, height] = station ? [station.width, station.height] : monitoring ? [monitoring.width, monitoring.height] : iso ? [iso.width, iso.height] : drawiconSizes.get(kind) ?? sizes[kind] ?? [160, 90];
  const element = {id: uniqueId('element'), kind, x, y, width, height, rotation: 0, layer: 0,
    templateVersion: 1, stroke: '#64748b', fill: iso ? iso.defaultFill : ['rectangle', 'ellipse', 'indicator'].includes(kind) ? '#f1f5f9' : 'none',
    strokeWidth: kind === 'busbar' ? 4 : 2, text: kind === 'value' ? '—' : ''};
  if (kind === 'wire') element.points = [{x: 0, y: 0}, {x: width, y: 0}, {x: width, y: height}];
  if (['bar', 'gauge'].includes(kind)) element.range = {minimum: 0, maximum: 100};
  if (monitoring) Object.assign(element, clone(monitoring.defaults));
  if (station) Object.assign(element, clone(station.defaults));
  // An image must receive a validated resourceId before it can be saved.
  return element;
}

export function createScene(projectId, screenId, name, template = 'blank') {
  const scene = {schemaVersion: 1, projectId, screenId, name, width: 1200, height: 720,
    background: '#ffffff', gridSize: 20, elements: [], resources: []};
  const add = (kind, x, y, fields = {}) => {
    const item = {...createElement(kind, x, y), layer: scene.elements.length, ...fields};
    scene.elements.push(item);
    return item;
  };
  if (template === 'feeder') {
    scene.width = 1920;
    scene.height = 820;
    scene.gridSize = 10;
    scene.drawingLayers = [
      {id: 'base', name: '母线与标题', hidden: false, locked: false},
      {id: 'feeders', name: '出线间隔', hidden: false, locked: false}
    ];
    add('rectangle', 0, 0, {width: 1920, height: 104, fill: '#f1f5f9', stroke: 'none', strokeWidth: 0});
    add('text', 48, 24, {width: 400, height: 56, text: '10 kV 出线监视', stroke: '#0f172a'});
    add('text', 48, 130, {width: 220, height: 34, text: 'Ⅰ段母线', stroke: '#334155'});
    const bus = add('busbar', 55, 176, {width: 1810, height: 8, stroke: '#334155', strokeWidth: 5});
    const groupId = uniqueId('group');
    const member = (kind, x, y, fields = {}) => add(kind, x, y, {groupId, drawingLayerId: 'feeders', stroke: '#334155', ...fields});
    const slot = (key, label, property, unit, decimals) => ({key, label: '101 ' + label, property, unit, decimals});
    const isolator = member('disconnector', 113, 244, {height: 56});
    const breaker = member('breaker', 113, 358, {height: 60, bindingSlot: slot('position', '开关位置', 'state', '', 0)});
    const motor = member('motor', 103, 478);
    for (const path of [connectPorts(bus, (135 - bus.x) / bus.width, isolator, 1),
      connectPorts(isolator, 2, breaker, 1), connectPorts(breaker, 2, motor, 1)]) member('wire', path.x, path.y, path);
    member('text', 65, 560, {text: '101 · 动力出线', width: 140, height: 32});
    member('rectangle', 65, 612, {width: 140, height: 108, strokeWidth: 1, stroke: '#dbe5f1', fill: '#f8fafc'});
    member('value', 70, 620, {width: 130, height: 42, text: '— A', bindingSlot: slot('current', '电流', 'value', 'A', 1)});
    member('value', 70, 667, {width: 130, height: 42, text: '— kW', bindingSlot: slot('power', '有功功率', 'value', 'kW', 1)});
  } else if (template === 'electrical') {
    add('rectangle', 0, 0, {width: 1200, height: 108, fill: '#f8fafc', stroke: 'none', strokeWidth: 0});
    add('text', 52, 26, {text: '10 kV 配电系统', width: 430, height: 42, stroke: '#0f172a'});
    add('text', 52, 70, {text: '单母线 · 三回出线 · 电气主接线图', width: 500, height: 26, stroke: '#64748b'});
    add('rectangle', 904, 34, {width: 244, height: 38, fill: '#ffffff', stroke: '#e2e8f0'});
    add('text', 918, 38, {text: '静态模板 / 点位待绑定', width: 218, height: 30, stroke: '#64748b'});
    for (const [index, label] of ['母线电压', '进线电流', '有功功率'].entries()) {
      const x = 52 + index * 376;
      add('rectangle', x, 132, {width: 344, height: 64, fill: '#f8fafc', stroke: '#e2e8f0'});
      add('text', x + 16, 150, {text: label, width: 150, height: 28, stroke: '#64748b'});
      add('value', x + 182, 143, {text: `— ${['kV', 'A', 'MW'][index]}`, width: 142, height: 42, stroke: '#475569'});
    }
    const bus = add('busbar', 182, 252, {width: 730, height: 8, stroke: '#334155', strokeWidth: 6});
    add('text', 932, 235, {text: 'Ⅰ段母线', width: 190, height: 28, stroke: '#334155'});
    add('text', 932, 265, {text: '10 kV / 50 Hz', width: 190, height: 24, stroke: '#64748b'});
    for (const [index, x] of [300, 568, 836].entries()) {
      const code = 101 + index;
      const isolator = add('disconnector', x - 22, 310, {height: 52, stroke: '#475569'});
      add('text', x + 30, 322, {text: `${code} QS`, width: 100, height: 26, stroke: '#475569'});
      const breaker = add('breaker', x - 22, 389, {height: 60, stroke: '#475569'});
      add('text', x + 30, 406, {text: `${code} QF`, width: 100, height: 26, stroke: '#475569'});
      const load = add(index === 1 ? 'transformer' : 'motor', x - (index === 1 ? 36 : 32), 484,
        {height: index === 1 ? 82 : 64, stroke: '#475569'});
      for (const path of [connectPorts(bus, (x - bus.x) / bus.width, isolator, 1),
        connectPorts(isolator, 2, breaker, 1), connectPorts(breaker, 2, load, 1)])
        add('wire', path.x, path.y, {...path, stroke: '#475569'});
      add('text', x - 94, 581, {text: ['101 · 动力出线', '102 · 1# 变压器', '103 · 辅机出线'][index],
        width: 188, height: 28, stroke: '#334155'});
      add('value', x - 62, 615, {text: '— A', width: 124, height: 34, stroke: '#64748b'});
    }
    add('wire', 52, 674, {width: 1096, height: 1, points: [{x: 0, y: 0}, {x: 1096, y: 0}], stroke: '#e2e8f0', strokeWidth: 1});
    add('text', 52, 687, {text: '图例：合 / 分状态由点位绑定决定 · 灰色表示待同步、陈旧或异常质量', width: 720, height: 22, stroke: '#64748b'});
    add('text', 864, 687, {text: '数值占位 · 不代表现场状态', width: 284, height: 22, stroke: '#64748b'});
  } else if (template === 'monitor') {
    scene.background = '#f8fafc';
    add('text', 52, 26, {text: '设备运行总览', width: 480, height: 44, stroke: '#0f172a'});
    add('text', 52, 78, {text: '电气量测与状态 · 绑定逻辑点后显示实时值、质量和时标', width: 800, height: 28, stroke: '#64748b'});
    add('rectangle', 938, 38, {width: 210, height: 36, fill: '#ffffff', stroke: '#e2e8f0'});
    add('text', 952, 43, {text: '静态模板 / 未绑定', width: 184, height: 26, stroke: '#64748b'});
    for (const [index, title] of ['母线电压', '运行电流', '有功功率', '设备状态'].entries()) {
      const x = 52 + (index % 2) * 568;
      const y = 148 + Math.floor(index / 2) * 240;
      const groupId = uniqueId('group');
      add('rectangle', x, y, {width: 528, height: 208, fill: '#ffffff', stroke: '#e2e8f0', groupId});
      add('rectangle', x + 24, y + 24, {width: 4, height: 26, fill: '#94a3b8', stroke: 'none', strokeWidth: 0, groupId});
      add('text', x + 40, y + 21, {text: title, width: 336, height: 32, stroke: '#334155', groupId});
      add('text', x + 408, y + 25, {text: `0${index + 1}`, width: 90, height: 24, stroke: '#94a3b8', groupId});
      add(index === 3 ? 'indicator' : 'value', x + 28, y + 80,
        {text: index === 3 ? '' : `— ${['kV', 'A', 'MW'][index]}`, width: index === 3 ? 40 : 420,
          height: index === 3 ? 40 : 62, stroke: '#475569', fill: index === 3 ? '#e2e8f0' : 'none', groupId});
      if (index === 3) add('text', x + 86, y + 83, {text: '状态待绑定', width: 350, height: 36, stroke: '#64748b', groupId});
      add('wire', x + 28, y + 159, {width: 472, height: 1, points: [{x: 0, y: 0}, {x: 472, y: 0}], stroke: '#f1f5f9', strokeWidth: 1, groupId});
      add('text', x + 28, y + 174, {text: index === 3 ? '未绑定 · 无实时状态' : '未绑定 · 等待配置逻辑点与来源节点',
        width: 472, height: 23, stroke: '#64748b', groupId});
    }
    add('text', 52, 654, {text: '说明：模板仅包含可编辑图元和数值占位；质量、源时间与接收时间在实时绑定后分别呈现。',
      width: 1096, height: 28, stroke: '#64748b'});
  } else if (template === 'substation') {
    scene.width = 1400;scene.height = 940;scene.background = '#f8fafc';
    add('text', 48, 26, {text: '变电站设备总览', width: 800, height: 46, stroke: '#0f172a'});
    add('text', 48, 78, {text: '立体设备 · 通过绑定槽配置状态与量测', width: 1000, height: 28, stroke: '#64748b'});
    const equipment = [
      ['isoPowerTransformer', '1# 主变压器', '主变油温', '°C', 'value'],
      ['isoCircuitBreaker', '户外断路器', '开关位置', '', 'state'],
      ['isoDisconnector', '隔离开关', '刀闸位置', '', 'state'],
      ['isoGisBay', 'GIS 间隔', '气体压力', 'MPa', 'value'],
      ['isoSwitchgear', '高压开关柜', '柜内温度', '°C', 'value'],
      ['isoDcCharger', '直流充电屏', '直流电压', 'V', 'value'],
      ['isoBatteryBank', '蓄电池组', '电池电压', 'V', 'value'],
      ['isoCoolingFan', '冷却风机', '风机运行', '', 'state'],
      ['isoWaterPump', '排水泵', '水泵运行', '', 'state']
    ];
    for (const [index, [kind, title, label, unit, property]] of equipment.entries()) {
      const x = 48 + index % 3 * 446, y = 136 + Math.floor(index / 3) * 256;
      const groupId = uniqueId('group');
      add('rectangle', x, y, {width: 412, height: 234, fill: '#ffffff', stroke: '#e2e8f0', groupId});
      add('text', x + 20, y + 16, {text: title, width: 372, height: 30, stroke: '#334155', groupId});
      const size = isometricSymbolMap.get(kind), scale = Math.min(174 / size.width, 150 / size.height);
      const slot = {key: `equipment-${index + 1}`, label, property, unit, decimals: property === 'value' ? 1 : 0};
      add(kind, x + 16, y + 57, {width: size.width * scale, height: size.height * scale, groupId,
        ...(property === 'state' ? {bindingSlot: {...slot}} : {})});
      add('text', x + 214, y + 82, {text: label, width: 178, height: 26, stroke: '#64748b', groupId});
      add(property === 'value' ? 'value' : 'text', x + 214, y + 116,
        {text: property === 'value' ? `— ${unit}` : '状态待绑定', width: 178, height: 38, stroke: '#475569', groupId, bindingSlot: {...slot}});
      add('text', x + 214, y + 181, {text: '逻辑点待配置', width: 178, height: 24, stroke: '#94a3b8', groupId});
    }
    add('text', 48, 910, {text: '模板仅包含静态图元和占位显示；批量绑定后保存草稿，随工程发布生效。', width: 1280, height: 24, stroke: '#64748b'});
  } else if (template !== 'blank') throw new RangeError('未知画面模板');
  return scene;
}

export function validateScene(scene) {
  const errors = [];
  const error = (path, message) => { if (errors.length < 100) errors.push(`${path}：${message}`); };
  const fields = (object, required, optional, path) => {
    if (!isObject(object)) { error(path, '必须是对象'); return false; }
    for (const key of required) if (!own(object, key)) error(`${path}.${key}`, '缺少必需字段');
    for (const key of Object.keys(object)) if (!required.includes(key) && !optional.includes(key)) error(`${path}.${key}`, '未知字段');
    return true;
  };
  const checkId = (value, path) => { if (typeof value !== 'string' || !idPattern.test(value)) error(path, 'ID 格式不合法'); };
  const number = (value, min, max, path, integer = false) => {
    if (!inRange(value, min, max, integer)) error(path, `需要 ${min}～${max} 的有限${integer ? '整数' : '数值'}`);
  };
  const text = (value, max, path, min = 0) => { if (!isText(value, max, min)) error(path, `文字长度必须在 ${min}～${max} 内`); };
  const color = (value, path, none = false) => { if (!isColor(value, none)) error(path, '颜色必须是 #RRGGBB' + (none ? ' 或 none' : '')); };
  if (!fields(scene, ['schemaVersion', 'projectId', 'screenId', 'name', 'width', 'height', 'background', 'gridSize', 'elements', 'resources'], ['componentTemplates', 'navigation', 'cadBackground', 'collector', 'drawingLayers'], '场景')) return errors;
  if(own(scene,'cadBackground')) for(const message of validateCadBackground(scene.cadBackground))error('cadBackground',message);
  if (scene.schemaVersion !== 1) error('schemaVersion', '仅支持版本 1');
  checkId(scene.projectId, 'projectId'); checkId(scene.screenId, 'screenId'); text(scene.name, 128, 'name', 1);
  if (typeof scene.name === 'string' && !scene.name.trim()) error('name', '画面名称不能为空白');
  number(scene.width, 100, 10000, 'width'); number(scene.height, 100, 10000, 'height');
  color(scene.background, 'background'); number(scene.gridSize, 1, 100, 'gridSize', true);
  const resourceIds = new Set();
  if (!Array.isArray(scene.resources) || scene.resources.length > 16) error('resources', '资源数组最多 16 项');
  if (Array.isArray(scene.resources)) for (const [index, resource] of scene.resources.slice(0, 16).entries()) {
    const path = `resources[${index}]`;
    if (!fields(resource, ['id', 'mediaType', 'sha256', 'dataBase64'], [], path)) continue;
    checkId(resource.id, `${path}.id`);
    if (resourceIds.has(resource.id)) error(`${path}.id`, '资源 ID 重复');
    resourceIds.add(resource.id);
    if (!['image/png', 'image/jpeg'].includes(resource.mediaType)) error(`${path}.mediaType`, '仅支持 PNG/JPEG');
    if (typeof resource.sha256 !== 'string' || !/^[0-9a-f]{64}$/.test(resource.sha256)) error(`${path}.sha256`, '需要 64 位小写十六进制摘要');
    const encoded = resource.dataBase64;
    if (typeof encoded !== 'string' || encoded.length < 4 || encoded.length > 699052
      || encoded.length % 4 !== 0 || !/^(?:[A-Za-z0-9+/]{4})*(?:[A-Za-z0-9+/]{2}==|[A-Za-z0-9+/]{3}=)?$/.test(encoded)) {
      error(`${path}.dataBase64`, '需要规范 Base64，单图最多 512 KiB');
    } else {
      try {
        const data = atob(encoded);
        if (btoa(data) !== encoded || data.length > 524288) error(`${path}.dataBase64`, '编码不规范或超过 512 KiB');
        const png = '\x89PNG\r\n\x1a\n';
        if (resource.mediaType === 'image/png' && (data.length < 24 || !data.startsWith(png) || data.slice(12, 16) !== 'IHDR')) error(path, 'PNG 签名不匹配');
        if (resource.mediaType === 'image/jpeg' && !(data.startsWith('\xff\xd8\xff') && data.endsWith('\xff\xd9'))) error(path, 'JPEG 签名不匹配');
        if (!rasterDimensionsValid(data, resource.mediaType === 'image/png')) error(path, '位图尺寸需要 1～4096，像素总量不超过 16 Mi；图片头必须完整');
      } catch { error(`${path}.dataBase64`, '无法解码资源'); }
    }
  }
  if (!Array.isArray(scene.elements) || scene.elements.length > 2000) error('elements', '图元数组最多 2000 项');
  const ids = new Set();
  if (Array.isArray(scene.elements)) for (const [index, element] of scene.elements.slice(0, 2000).entries()) {
    const path = `elements[${index}]`;
    if (!fields(element, ['id', 'kind', 'x', 'y', 'width', 'height', 'rotation', 'layer', 'templateVersion', 'stroke', 'fill', 'strokeWidth', 'text'],
      ['groupId', 'componentRef', 'panel', 'electrical', 'displayRules', 'drawingLayerId', 'linkScreenId', 'points', 'startAnchor', 'endAnchor', 'binding', 'resourceId', 'bindingSlot', 'range', 'flow', 'zones', 'arc', 'cornerRadius', 'statusBindings', 'fillGradient', 'equipmentId', 'placementStatus', 'modelRef', 'primaryRef'], path)) continue;
    if(own(element,'equipmentId'))checkId(element.equipmentId,`${path}.equipmentId`);
    if (own(element, 'modelRef')) {
      const ref = element.modelRef, field = path + '.modelRef';
      if (scene.collector || !own(element, 'equipmentId') || own(element, 'componentRef'))
        error(field, '模型标记仅适用于普通画面的独立设备图元');
      if (fields(ref, ['schemaVersion', 'role', 'baseline'], ['slotId'], field)) {
        const types = {frame:'rectangle', symbol:null, title:'text', subtitle:'text', slotLabel:'text', slotValue:'value'};
        if (ref.schemaVersion !== 1 || typeof ref.role !== 'string' || !own(types, ref.role)
            || (types[ref.role] && element.kind !== types[ref.role])) error(field, '模型版本或图元角色不匹配');
        if (typeof ref.baseline !== 'string' || !/^[0-9a-f]{16}$/.test(ref.baseline)) error(field, '模型基线格式无效');
        if (['slotLabel', 'slotValue'].includes(ref.role)) checkId(ref.slotId, field + '.slotId');
        else if (own(ref, 'slotId')) error(field, '只有槽标签和读数需要设备槽 ID');
      }
    }
    if(own(element,'placementStatus')&&(!own(element,'equipmentId')||!['provisional','automatic','manual'].includes(element.placementStatus)))error(`${path}.placementStatus`,'位置状态须关联实际设备');
    checkId(element.id, `${path}.id`);
    if (ids.has(element.id)) error(`${path}.id`, '图元 ID 重复');
    ids.add(element.id);
    if (!kindSet.has(element.kind)) error(`${path}.kind`, '未知图元类型');
    number(element.x, -100000, 100000, `${path}.x`); number(element.y, -100000, 100000, `${path}.y`);
    number(element.width, 1, 10000, `${path}.width`); number(element.height, 1, 10000, `${path}.height`);
    number(element.rotation, -360, 360, `${path}.rotation`); number(element.layer, -10000, 10000, `${path}.layer`, true);
    if (element.templateVersion !== 1) error(`${path}.templateVersion`, '仅支持图元版本 1');
    color(element.stroke, `${path}.stroke`, true); color(element.fill, `${path}.fill`, true);
    if (own(element, 'fillGradient')) {
      const gradientPath = `${path}.fillGradient`, gradient = element.fillGradient;
      if (!['rectangle', 'roundRectangle', 'polygon', 'ellipse'].includes(element.kind))
        error(gradientPath, '仅矩形、圆角矩形、多边形和椭圆支持填充渐变');
      if (fields(gradient, ['direction', 'from', 'to'], [], gradientPath)) {
        if (!['vertical', 'horizontal', 'diagonal'].includes(gradient.direction))
          error(`${gradientPath}.direction`, '仅支持 vertical、horizontal 或 diagonal');
        color(gradient.from, `${gradientPath}.from`); color(gradient.to, `${gradientPath}.to`);
      }
    }
    number(element.strokeWidth, 0, 20, `${path}.strokeWidth`); text(element.text, 512, `${path}.text`);
    for (const key of ['groupId', 'linkScreenId']) if (own(element, key)) checkId(element[key], `${path}.${key}`);
    if (own(element, 'bindingSlot')) {
      const slot = element.bindingSlot, slotPath = `${path}.bindingSlot`;
      if (fields(slot, ['key', 'label', 'property', 'unit', 'decimals'], [], slotPath)) {
        checkId(slot.key, `${slotPath}.key`); text(slot.label, 128, `${slotPath}.label`, 1);
        if (typeof slot.label === 'string' && !slot.label.trim()) error(`${slotPath}.label`, '插槽名称不能为空白');
        if (!['value', 'state'].includes(slot.property)) error(`${slotPath}.property`, '需要 value 或 state');
        text(slot.unit, 32, `${slotPath}.unit`); number(slot.decimals, 0, 6, `${slotPath}.decimals`, true);
      }
    }
    if (['bar', 'gauge', ...monitoringRangeKinds].includes(element.kind)) {
      if (fields(element.range, ['minimum', 'maximum'], [], `${path}.range`)) {
        number(element.range.minimum, -1e12, 1e12, `${path}.range.minimum`);
        number(element.range.maximum, -1e12, 1e12, `${path}.range.maximum`);
        if (!(element.range.minimum < element.range.maximum)) error(`${path}.range`, '量程下限必须小于上限');
      }
    } else if (own(element, 'range')) error(`${path}.range`, '仅量测仪表支持量程');
    if (own(element, 'zones')) {
      if (!monitoringZoneKinds.includes(element.kind)) error(`${path}.zones`, '该图元不支持警戒区间');
      else if (fields(element.zones, ['warning', 'danger'], [], `${path}.zones`)) {
        number(element.zones.warning, -1e12, 1e12, `${path}.zones.warning`);
        number(element.zones.danger, -1e12, 1e12, `${path}.zones.danger`);
        if (!(element.range?.minimum <= element.zones.warning && element.zones.warning < element.zones.danger
          && element.zones.danger <= element.range?.maximum)) error(`${path}.zones`, '警戒值需要在量程内且小于危险值');
      }
    }
    if (element.kind === 'flowLine') {
      if (fields(element.flow, ['mode', 'animated'], [], `${path}.flow`)) {
        if (!['forward', 'reverse', 'both', 'value'].includes(element.flow.mode)) error(`${path}.flow.mode`, '未知流向模式');
        if (typeof element.flow.animated !== 'boolean') error(`${path}.flow.animated`, '需要布尔值');
      }
    } else if (own(element, 'flow')) error(`${path}.flow`, '仅动态流向线支持流向设置');
    if (element.kind === 'arc') {
      if (fields(element.arc, ['startAngle', 'spanAngle'], [], `${path}.arc`)) {
        number(element.arc.startAngle, 0, 360, `${path}.arc.startAngle`);
        number(element.arc.spanAngle, -360, 360, `${path}.arc.spanAngle`);
        if (element.arc.spanAngle === 0) error(`${path}.arc.spanAngle`, '圆弧角度不能为零');
      }
    } else if (own(element, 'arc')) error(`${path}.arc`, '仅圆弧支持角度设置');
    if (element.kind === 'roundRectangle') number(element.cornerRadius, 0, 50, `${path}.cornerRadius`);
    else if (own(element, 'cornerRadius')) error(`${path}.cornerRadius`, '仅圆角矩形支持圆角比例');
    if (['wire', 'polygon'].includes(element.kind)) {
      const polygon = element.kind === 'polygon', minimum = polygon ? 3 : 2, maximum = polygon ? 64 : 128;
      if (!Array.isArray(element.points) || element.points.length < minimum || element.points.length > maximum)
        error(`${path}.points`, `坐标点需要 ${minimum}～${maximum} 项`);
      if (Array.isArray(element.points)) for (const [pointIndex, point] of element.points.slice(0, maximum).entries()) {
        const pointPath = `${path}.points[${pointIndex}]`;
        if (fields(point, ['x', 'y'], [], pointPath)) {
          number(point.x, polygon ? 0 : -100000, polygon ? element.width : 100000, `${pointPath}.x`);
          number(point.y, polygon ? 0 : -100000, polygon ? element.height : 100000, `${pointPath}.y`);
        }
      }
    } else if (own(element, 'points')) error(`${path}.points`, '仅连线和多边形支持坐标点');
    if (element.kind === 'image') {
      checkId(element.resourceId, `${path}.resourceId`);
      if (!resourceIds.has(element.resourceId)) error(`${path}.resourceId`, '图片资源不存在');
    } else if (own(element, 'resourceId')) error(`${path}.resourceId`, '只有图片可引用资源');
    const validateBinding = (binding, bindingPath, secondary = false) => {
      if (!fields(binding, ['pointId', 'nodeId', 'property', 'unit', 'decimals', 'states'], [], bindingPath)) return;
      checkId(binding.pointId, `${bindingPath}.pointId`); checkId(binding.nodeId, `${bindingPath}.nodeId`);
      if (!(secondary ? binding.property === 'state' : ['value', 'state'].includes(binding.property)))
        error(`${bindingPath}.property`, secondary ? '组合状态只接受 state 绑定' : '需要 value 或 state');
      text(binding.unit, 32, `${bindingPath}.unit`); number(binding.decimals, 0, 6, `${bindingPath}.decimals`, true);
      if (!Array.isArray(binding.states) || binding.states.length > 32) error(`${bindingPath}.states`, '状态映射最多 32 项');
      const values = new Set();
      if (Array.isArray(binding.states)) for (const [stateIndex, state] of binding.states.slice(0, 32).entries()) {
        const statePath = `${bindingPath}.states[${stateIndex}]`;
        if (!fields(state, ['value', 'color', 'label'], ['meaning'], statePath)) continue;
        text(state.value, 128, `${statePath}.value`); color(state.color, `${statePath}.color`); text(state.label, 512, `${statePath}.label`);
        if (own(state, 'meaning') && !stateMeanings.includes(state.meaning)) error(`${statePath}.meaning`, '未知显示语义');
        if (values.has(state.value)) error(`${statePath}.value`, '状态值重复');
        values.add(state.value);
      }
    };
    if (own(element, 'binding')) validateBinding(element.binding, `${path}.binding`);
    if (own(element, 'statusBindings') && fields(element.statusBindings, [], statusRoleKeys, `${path}.statusBindings`)) {
      for (const [role, binding] of Object.entries(element.statusBindings))
        validateBinding(binding, `${path}.statusBindings.${role}`, true);
    }
  }
  validatePrimaryReferences(scene,error);
  validateElectrical(scene,error);
  validatePanels(scene, error);
  if (Array.isArray(scene.elements)) scene.elements.slice(0, 2000).forEach((e,i) => {
    if (e && own(e,'displayRules')) {
      const message = validateDisplayRules(e.displayRules,ids);
      if (message) error('elements[' + i + '].displayRules',message);
    }
  });
  validateDrawingLayers(scene, error);
  validateWireAnchors(scene.elements, error);
  for (const message of validateCollector(scene)) error('collector', message);
  if (Array.isArray(scene.elements) && collectBindings(scene).length > screenPointLimit(scene)) error('elements', `整幅画面最多绑定 ${screenPointLimit(scene)} 个不同来源点`);
  if (own(scene, 'navigation') && fields(scene.navigation, ['placement', 'groupId'], [], 'navigation')) {
    if (scene.navigation.placement !== 'bottom') error('navigation.placement', '仅支持 bottom');
    checkId(scene.navigation.groupId, 'navigation.groupId');
    if (!sceneNavigationItems(scene).length)
      error('navigation', '导航组须包含 1～32 个纯画面跳转，每个目标有一个不超过 64 字符的非空文字标签，不能绑定点位');
  }
  let templateElements = 0;
  const templateIds = new Set(), masterVersions = new Set(), masterMembers = new Map();
  let resourceBytes = (Array.isArray(scene.resources) ? scene.resources : []).reduce((sum, resource) => sum + (typeof resource?.dataBase64 === 'string' ? resource.dataBase64.length / 4 * 3 - (resource.dataBase64.endsWith('==') ? 2 : resource.dataBase64.endsWith('=') ? 1 : 0) : 0), 0);
  if (own(scene, 'componentTemplates')) {
    if (!Array.isArray(scene.componentTemplates) || scene.componentTemplates.length > 32) error('componentTemplates', '组件模板最多 32 个');
    if (Array.isArray(scene.componentTemplates)) for (const [index, template] of scene.componentTemplates.slice(0, 32).entries()) {
      const path = `componentTemplates[${index}]`;
      if (!fields(template, ['schemaVersion', 'id', 'name', 'width', 'height', 'elements', 'resources'], ['master'], path)) continue;
      checkId(template.id, `${path}.id`);
      if (templateIds.has(template.id)) error(`${path}.id`, '模板 ID 重复');
      templateIds.add(template.id);
      if (own(template, 'master') && fields(template.master, ['id', 'version'], [], `${path}.master`)) {
        const {id, version} = template.master;
        checkId(id, `${path}.master.id`);
        number(version, 1, 1000000, `${path}.master.version`, true);
        if (typeof id === 'string' && Number.isInteger(version)) {
          const key = `${id}:${version}`;
          if (masterVersions.has(key)) error(`${path}.master`, '同一组件母版的版本重复');
          masterVersions.add(key);
        }
        if (Array.isArray(template.elements))
          masterMembers.set(template.id, new Set(template.elements.slice(0, 200).map(e => e?.id)));
      }
      if (template.schemaVersion !== 1) error(`${path}.schemaVersion`, '仅支持组件版本 1');
      text(template.name, 128, `${path}.name`, 1);
      number(template.width, 1, 10000, `${path}.width`); number(template.height, 1, 10000, `${path}.height`);
      if (!Array.isArray(template.elements) || template.elements.length < 1 || template.elements.length > 200) error(`${path}.elements`, '每个模板需要 1～200 个图元');
      templateElements += Array.isArray(template.elements) ? template.elements.length : 0;
      const slots = new Map();
      if (Array.isArray(template.elements)) for (const element of template.elements) {
        if (element && (own(element,'panel') || own(element,'electrical') || own(element,'displayRules'))) error(path,'组件模板不能保存运行面板、电气角色或动态规则');
        if (element && own(element, 'componentRef')) error(path, '组件模板不能嵌套母版引用');
        if (element && (own(element, 'binding') || own(element, 'statusBindings') || own(element, 'linkScreenId') || own(element, 'equipmentId') || own(element,'primaryRef'))) error(path, '组件模板不保存实际点位绑定或画面跳转');
        if (element?.bindingSlot) {
          const slot = element.bindingSlot, signature = JSON.stringify([slot.label, slot.property, slot.unit, slot.decimals]);
          if (slots.has(slot.key) && slots.get(slot.key) !== signature) error(path, '相同插槽的显示设置必须一致');
          slots.set(slot.key, signature);
        }
      }
      for (const message of validateScene({schemaVersion: 1, projectId: 'template', screenId: template.id, name: template.name,
        width: Math.max(100, template.width), height: Math.max(100, template.height), background: '#ffffff', gridSize: 1,
        elements: template.elements, resources: template.resources})) error(path, message);
      if (Array.isArray(template.resources)) resourceBytes += template.resources.reduce((sum, resource) => sum + (typeof resource?.dataBase64 === 'string' ? resource.dataBase64.length / 4 * 3 - (resource.dataBase64.endsWith('==') ? 2 : resource.dataBase64.endsWith('=') ? 1 : 0) : 0), 0);
    }
    if (templateElements > 2000) error('componentTemplates', '模板图元合计超过 2000 个');
  }
  // A group may also contain local additions, or omit members removed at the station.
  const instances = new Map();
  if (Array.isArray(scene.elements)) for (const [index, element] of scene.elements.slice(0, 2000).entries()) {
    if (!element || !own(element, 'componentRef')) continue;
    const path = `elements[${index}].componentRef`, ref = element.componentRef;
    if (!fields(ref, ['templateId', 'memberId'], [], path)) continue;
    checkId(ref.templateId, `${path}.templateId`);
    checkId(ref.memberId, `${path}.memberId`);
    if (!masterMembers.get(ref.templateId)?.has(ref.memberId)) error(path, '引用的母版快照或成员不存在');
    if (!own(element, 'groupId')) { error(path, '母版成员必须属于实例组'); continue; }
    if (!instances.has(element.groupId)) instances.set(element.groupId, {templateId: ref.templateId, members: new Set()});
    const group = instances.get(element.groupId);
    if (group.templateId !== ref.templateId) error(path, '同一实例组只能关联一个母版快照');
    if (group.members.has(ref.memberId)) error(path, '实例组内的母版成员重复');
    group.members.add(ref.memberId);
  }
  if (resourceBytes > 2097152) error('resources', '场景及模板资源解码后合计超过 2 MiB');
  try { if (new TextEncoder().encode(JSON.stringify(scene)).length > 2097152) error('场景', '完整场景超过 2 MiB'); }
  catch { error('场景', '必须是可序列化的场景数据'); }
  return errors;
}

// Only an explicit declaration assigns navigation semantics to a graphic group.
// Legacy groups and ordinary screen links continue to render inside the canvas.
export function sceneNavigationItems(scene) {
  if (!isObject(scene?.navigation) || Object.keys(scene.navigation).length !== 2
      || scene.navigation.placement !== 'bottom' || typeof scene.navigation.groupId !== 'string'
      || !idPattern.test(scene.navigation.groupId)
      || !Array.isArray(scene.elements)) return [];
  const group = scene.elements.filter(element => element?.groupId === scene.navigation.groupId);
  if (!group.length) return [];
  const targets = new Set(), labels = new Map();
  for (const element of group) {
    if (!['rectangle', 'text'].includes(element.kind) || typeof element.linkScreenId !== 'string'
        || !idPattern.test(element.linkScreenId)
        || ['binding', 'statusBindings', 'bindingSlot', 'panel', 'electrical', 'displayRules'].some(key => own(element, key))) return [];
    targets.add(element.linkScreenId);
    if (targets.size > 32) return [];
    if (element.kind === 'text') {
      if (typeof element.text !== 'string' || !element.text.trim() || element.text.length > 64
          || labels.has(element.linkScreenId)) return [];
      labels.set(element.linkScreenId, element.text.trim());
    }
  }
  if ([...targets].some(target => !labels.has(target))) return [];
  return [...labels].map(([screenId, label]) => ({screenId, label}));
}

export function collectBindings(scene) {
  const bindings = new Map();
  for (const element of scene.elements) {
    if (!element) continue;
    for (const binding of [element.binding, ...Object.values(isObject(element.statusBindings) ? element.statusBindings : {})]) {
      if (!isObject(binding)) continue;
      const {nodeId, pointId} = binding;
      bindings.set(`${nodeId}\0${pointId}`, {nodeId, pointId});
    }
  }
  return [...bindings.values()];
}

const historyLabel = (label, fallback = '编辑') => typeof label === 'string' && label.trim()
  ? label.trim().slice(0, 128) : fallback;
const labelsFor = (items, labels) => items.map((_, index) => historyLabel(labels?.[index]));
export const createHistory = (scene, label = '初始状态') => ({past: [], present: clone(scene), future: [],
  pastLabels: [], presentLabel: historyLabel(label, '初始状态'), futureLabels: [], mergeKey: '', mergeAt: 0});

/** Labels are local editor metadata. Optional merging only joins consecutive edits with the same explicit key. */
export function commit(history, scene, label = '编辑', options = {}) {
  if (JSON.stringify(history.present) === JSON.stringify(scene)) return history;
  const mergeKey = typeof options.mergeKey === 'string' && options.mergeKey.length <= 128 ? options.mergeKey : '';
  const now = typeof options.now === 'number' && Number.isFinite(options.now) ? options.now : Date.now();
  const mergeWindow = typeof options.mergeWindowMs === 'number' && Number.isFinite(options.mergeWindowMs)
    ? Math.max(0, Math.min(5000, options.mergeWindowMs)) : 750;
  const canMerge = mergeKey && history.mergeKey === mergeKey && !history.future.length
    && typeof history.mergeAt === 'number' && now >= history.mergeAt && now - history.mergeAt <= mergeWindow;
  const pastLabels = labelsFor(history.past, history.pastLabels);
  return {past: canMerge ? history.past : [...history.past, clone(history.present)].slice(-60),
    present: clone(scene), future: [],
    pastLabels: canMerge ? pastLabels : [...pastLabels, historyLabel(history.presentLabel)].slice(-60),
    presentLabel: historyLabel(label), futureLabels: [], mergeKey, mergeAt: now};
}
export function undo(history) {
  if (!history.past.length) return history;
  const pastLabels = labelsFor(history.past, history.pastLabels);
  return {past: history.past.slice(0, -1), present: clone(history.past.at(-1)), future: [clone(history.present), ...history.future],
    pastLabels: pastLabels.slice(0, -1), presentLabel: pastLabels.at(-1),
    futureLabels: [historyLabel(history.presentLabel), ...labelsFor(history.future, history.futureLabels)], mergeKey: '', mergeAt: 0};
}
export function redo(history) {
  if (!history.future.length) return history;
  const futureLabels = labelsFor(history.future, history.futureLabels);
  return {past: [...history.past, clone(history.present)].slice(-60), present: clone(history.future[0]), future: history.future.slice(1),
    pastLabels: [...labelsFor(history.past, history.pastLabels), historyLabel(history.presentLabel)].slice(-60),
    presentLabel: futureLabels[0], futureLabels: futureLabels.slice(1), mergeKey: '', mergeAt: 0};
}
export function historySteps(history) {
  const labels = [...labelsFor(history.past, history.pastLabels), historyLabel(history.presentLabel),
    ...labelsFor(history.future, history.futureLabels)];
  return labels.map((label, index) => ({index, label, current: index === history.past.length}));
}
export function jumpHistory(history, index) {
  const count = history.past.length + 1 + history.future.length;
  if (count > 61 || !Number.isInteger(index) || index < 0 || index >= count) throw new RangeError('历史位置不在可恢复范围内。');
  let result = history;
  while (result.past.length > index) result = undo(result);
  while (result.past.length < index) result = redo(result);
  return result;
}

function selectedElements(scene, ids, {expandGroups = true} = {}) {
  const selected = new Set(ids);
  if (!expandGroups) return scene.elements.filter(item => selected.has(item.id));
  const groups = new Set(scene.elements.filter(item => selected.has(item.id) && item.groupId).map(item => item.groupId));
  return scene.elements.filter(item => selected.has(item.id) || groups.has(item.groupId));
}
const mapSelected = (scene, selected, transform) => {
  const ids = new Set(selected.map(item => item.id));
  return {...scene, elements: scene.elements.map(item => ids.has(item.id) ? transform(item) : item)};
};
export function moveElements(scene, ids, dx, dy, snap = true, options) {
  const selected = selectedElements(scene, ids, options);
  if (!selected.length || !Number.isFinite(dx) || !Number.isFinite(dy)) return scene;
  if (snap) {
    const boxes = selected.map(elementBounds);
    const left = Math.min(...boxes.map(box => box.left)); const top = Math.min(...boxes.map(box => box.top));
    dx = Math.round((left + dx) / scene.gridSize) * scene.gridSize - left;
    dy = Math.round((top + dy) / scene.gridSize) * scene.gridSize - top;
  }
  dx = Math.min(100000 - Math.max(...selected.map(item => item.x)), Math.max(-100000 - Math.min(...selected.map(item => item.x)), dx));
  dy = Math.min(100000 - Math.max(...selected.map(item => item.y)), Math.max(-100000 - Math.min(...selected.map(item => item.y)), dy));
  return syncWireAnchors(mapSelected(scene, selected, item => ({...item, x: item.x + dx, y: item.y + dy})), scene);
}
export function alignElements(scene, ids, mode) {
  if (!['left', 'right', 'top', 'bottom', 'center', 'middle'].includes(mode)) throw new RangeError('未知对齐方式');
  const selected = selectedElements(scene, ids);
  const units = new Map();
  for (const item of selected) {
    const key = item.groupId ? `group:${item.groupId}` : `element:${item.id}`;
    if (!units.has(key)) units.set(key, []);
    units.get(key).push(item);
  }
  if (units.size < 2) return scene;
  const bounds = items => {
    const boxes = items.map(elementBounds);
    return {left: Math.min(...boxes.map(box => box.left)), top: Math.min(...boxes.map(box => box.top)),
      right: Math.max(...boxes.map(box => box.right)), bottom: Math.max(...boxes.map(box => box.bottom))};
  };
  const all = bounds(selected); const offsets = new Map();
  for (const items of units.values()) {
    const box = bounds(items); let dx = 0; let dy = 0;
    if (mode === 'left') dx = all.left - box.left;
    if (mode === 'right') dx = all.right - box.right;
    if (mode === 'top') dy = all.top - box.top;
    if (mode === 'bottom') dy = all.bottom - box.bottom;
    if (mode === 'center') dx = (all.left + all.right - box.left - box.right) / 2;
    if (mode === 'middle') dy = (all.top + all.bottom - box.top - box.bottom) / 2;
    dx = Math.min(100000 - Math.max(...items.map(item => item.x)), Math.max(-100000 - Math.min(...items.map(item => item.x)), dx));
    dy = Math.min(100000 - Math.max(...items.map(item => item.y)), Math.max(-100000 - Math.min(...items.map(item => item.y)), dy));
    for (const item of items) offsets.set(item.id, {dx, dy});
  }
  return syncWireAnchors(mapSelected(scene, selected, item => ({...item,
    x: item.x + offsets.get(item.id).dx, y: item.y + offsets.get(item.id).dy})), scene);
}
export function groupElements(scene, ids) {
  const selected = selectedElements(scene, ids);
  if (selected.length < 2) return scene;
  const instances = new Set(selected.filter(e => e.componentRef).map(e => e.groupId));
  if (instances.size > 1) throw new Error('不能合并多个母版实例，请先解组需要解除关联的实例。');
  const groupId = instances.values().next().value ?? uniqueId('group');
  const result = mapSelected(scene, selected, item => ({...item, groupId}));
  if (scene.navigation && selected.some(element => element.groupId === scene.navigation.groupId)) {
    const navigation = {...scene.navigation, groupId};
    if (sceneNavigationItems({...result, navigation}).length) result.navigation = navigation;
    else delete result.navigation;
  }
  return result;
}
export function ungroupElements(scene, ids) {
  const result = mapSelected(scene, selectedElements(scene, ids), ({groupId, componentRef, ...item}) => item);
  if (result.navigation && !sceneNavigationItems(result).length) delete result.navigation;
  return result;
}
export function duplicateElements(scene, ids, options) {
  const selected = selectedElements(scene, ids, options);
  if (!selected.length || selected.length + scene.elements.length > 2000) return scene;
  if (selected.some(portOf)) throw new Error('跨图端口不能直接复制，请为副本单独建立跨图接线。');
  const groups = new Map(); const offset = scene.gridSize * 2;
  const layer = Math.max(0, ...scene.elements.map(item => item.layer));
  const idMap = new Map(selected.map(item => [item.id, uniqueId('element')]));
  const partial = new Set(scene.elements.filter(e => e.groupId && !idMap.has(e.id)).map(e => e.groupId));
  const copied = selected.map((item, index) => {
    const copy = {...clone(item), id: idMap.get(item.id), x: item.x + offset, y: item.y + offset, layer: Math.min(10000, layer + index + 1)};
    if (partial.has(item.groupId)) delete copy.componentRef;
    // A local duplicate is an independent view, never a second synchronization target.
    if (copy.modelRef || copy.primaryRef) { delete copy.primaryRef; delete copy.modelRef; delete copy.equipmentId; delete copy.placementStatus; }
    if (copy.groupId) { if (!groups.has(copy.groupId)) groups.set(copy.groupId, uniqueId('group')); copy.groupId = groups.get(copy.groupId); }
    return remapDisplaySources(remapWireAnchors(copy, idMap), idMap);
  });
  const result = {...scene, elements: [...scene.elements, ...copied]};
  if (copied.some(e => e.panel)) {
    const errors = validateScene(result);
    if (errors.length) throw new Error(errors[0]);
  }
  return result;
}
export function deleteElements(scene, ids, options) {
  const removed = new Set(selectedElements(scene, ids, options).map(item => item.id));
  if (scene.elements.some(e => removed.has(e.id) && portOf(e))) throw new Error('请先解除跨图接线，再删除端口。');
  for (const e of scene.elements) if (e.primaryRef?.role === 'lead' &&
      (removed.has(e.startAnchor.elementId) || removed.has(e.endAnchor.elementId))) removed.add(e.id);
  const retained = scene.elements.filter(item => !removed.has(item.id));
  checkRemovedSources(retained,removed);
  const idMap = new Map(retained.map(item => [item.id, item.id]));
  const elements = retained.map(item => remapWireAnchors(item, idMap));
  const usedResources = new Set(elements.filter(item => item.kind === 'image').map(item => item.resourceId));
  const result = {...scene, elements, resources: scene.resources.filter(resource => usedResources.has(resource.id))};
  if (result.navigation && !sceneNavigationItems(result).length) delete result.navigation;
  return result;
}

function valueText(value, decimals) {
  if (!isObject(value)) return {key: '', text: '—', valid: false};
  if (value.kind === 'singlePoint' && typeof value.value === 'boolean') return {key: String(value.value), text: value.value ? '合' : '分', valid: true};
  if (value.kind === 'doublePoint' && ['on', 'off', 'intermediate', 'indeterminate'].includes(value.value))
    return {key: value.value, text: {on: '合', off: '分', intermediate: '中间态', indeterminate: '不确定'}[value.value], valid: true};
  if (['int64', 'uint64'].includes(value.kind) && typeof value.value === 'string'
    && (value.kind === 'uint64' ? /^(0|[1-9][0-9]*)$/ : /^-?(0|[1-9][0-9]*)$/).test(value.value))
    return {key: value.value, text: value.value, valid: true};
  if (value.kind === 'float64' && typeof value.value === 'number' && Number.isFinite(value.value))
    return {key: String(value.value), text: value.value.toFixed(decimals), valid: true};
  if (value.kind === 'enumeration' && typeof value.code === 'string') return {key: value.code, text: value.code, valid: true};
  if (value.kind === 'text' && typeof value.value === 'string') return {key: value.value, text: value.value, valid: true};
  if (value.kind === 'decimal' && typeof value.coefficient === 'string' && /^-?(0|[1-9][0-9]*)$/.test(value.coefficient) && Number.isInteger(value.scale)) {
    const negative = value.coefficient.startsWith('-'); const digits = value.coefficient.replace(/^-/, '');
    let text;
    if (Math.abs(value.scale) > 64) text = `${value.coefficient} × 10^${-value.scale}`;
    else if (value.scale <= 0) text = digits + '0'.repeat(-value.scale);
    else { const padded = digits.padStart(value.scale + 1, '0'); text = `${padded.slice(0, -value.scale)}.${padded.slice(-value.scale)}`; }
    if (negative && Math.abs(value.scale) <= 64) text = `-${text}`;
    return {key: text, text, valid: true};
  }
  return {key: '', text: '—', valid: false};
}

// 0/1 are explicit single-point mapping aliases; enumeration codes remain literal.
export function mappedDiscreteState(binding, value) {
  const key = value?.kind === 'enumeration' ? value.code : String(value?.value);
  const alias = value?.kind === 'singlePoint' && typeof value.value === 'boolean' ? (value.value ? '1' : '0') : null;
  const matches = binding.states?.filter(state => state.value === key || alias !== null && state.value === alias) || [];
  return matches.length === 1 ? matches[0] : undefined;
}
export function displayState(element, pointState, confirmed = true) {
  const binding = element.binding;
  const base = {text: element.text, color: element.stroke, status: 'static', quality: null, sourceTime: null, receivedTime: null};
  if (!binding) return base;
  const point = pointState?.point;
  const quality = point?.quality ?? null;
  const value = valueText(point?.value, binding.decimals ?? 2);
  let status = 'current';
  if (!confirmed || !point || pointState.availability !== 'current') status = pointState?.availability === 'stale' ? 'stale' : 'unknown';
  else if (!value.valid || !quality || !['good', 'suspect', 'bad'].includes(quality.validity) || quality.freshness === 'unknown') status = 'unknown';
  else if (quality.freshness !== 'fresh') status = 'stale';
  else if (quality.validity === 'bad') status = 'bad';
  else if (quality.test) status = 'test';
  else if (quality.substituted) status = 'substituted';
  else if (quality.validity === 'suspect') status = 'suspect';
  else if (point.value.kind === 'doublePoint' && ['intermediate', 'indeterminate'].includes(value.key)) status = value.key;
  const mapped = ['singlePoint','doublePoint','enumeration'].includes(point?.value?.kind) ? mappedDiscreteState(binding, point.value) : binding.states?.find(state => state.value === value.key);
  const genericEquipment = element.modelRef?.role === 'slotValue' || (stationSymbolMap.has(element.kind) && !stationSymbolMap.get(element.kind).contact) || monitoringSymbolMap.has(element.kind) || (isometricSymbolMap.has(element.kind) && !isometricSymbolMap.get(element.kind).contact)
    || (!!element.bindingSlot && !isometricSymbolMap.get(element.kind)?.contact && !['breaker', 'disconnector', 'earthingSwitch', 'loadSwitch', 'drawiconSwitch', 'drawiconDisconnector', 'drawiconEarthSwitch', 'drawiconTruckSwitch', 'drawiconBusTieSwitch'].includes(element.kind));
  const unconfiguredCollectorState = !!element.bindingSlot && ['breaker','disconnector'].includes(element.kind) && binding.property === 'state' && binding.states?.length === 0;
  if (unconfiguredCollectorState && status === 'current') status = 'unknown';
  let color = mapped?.color ?? element.stroke;
  if (binding.property === 'state' && !mapped && !genericEquipment) color = ['true', 'on', '1'].includes(value.key) ? '#dc2626'
    : ['false', 'off', '0'].includes(value.key) ? '#16a34a' : '#64748b';
  if (status !== 'current') color = '#64748b';
  const plainText = genericEquipment && ['singlePoint', 'doublePoint'].includes(point?.value?.kind) && ['true', 'false', 'on', 'off'].includes(value.key) ? value.key : value.text;
  const text = unconfiguredCollectorState ? '状态未配置' : binding.property === 'value' && point?.value?.kind === 'singlePoint' && value.valid
    ? (point.value.value ? '1' : '0') : mapped?.label ?? plainText;
  return {text: binding.property === 'value' && binding.unit && value.valid ? `${text} ${binding.unit}` : text,
    color, status, quality, sourceTime: point?.sourceTime ?? null, receivedTime: point?.receivedTime ?? null};
}
