import {createElement, createScene, validateScene} from './model.mjs';
import {isometricSymbols} from './isometric/catalog.mjs';
import {stationSymbols, stationSymbolMap} from './station/catalog.mjs';

// This local layout document describes display geometry, not a CAD parser or
// engineering/point model. Only ordinary Scene v1 values leave this module.
const allowedKinds = new Set([...isometricSymbols, ...stationSymbols].map(item => item.kind).concat('cabinetRow'));
const own = (object, key) => Object.hasOwn(object, key);
const plain = value => value !== null && typeof value === 'object' && !Array.isArray(value)
  && [Object.prototype, null].includes(Object.getPrototypeOf(value));
const validId = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
const validName = value => typeof value === 'string' && value.trim().length > 0 && value.length <= 128;
const finite = value => typeof value === 'number' && Number.isFinite(value);
const samePoint = (a, b) => a[0] === b[0] && a[1] === b[1];
const cross = (a, b, c) => (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
const pointsOf = polygon => polygon.length > 1 && samePoint(polygon[0], polygon.at(-1)) ? polygon.slice(0, -1) : polygon;
const short = (value, maximum = 22) => [...value].length > maximum ? [...value].slice(0, maximum - 1).join('') + '…' : value;

function objectFields(value, keys, path, errors) {
  if (!plain(value)) {errors.push(`${path}：需要普通 JSON 对象`);return false;}
  const allowed = new Set(keys);
  for (const key of Reflect.ownKeys(value)) {
    const descriptor = Object.getOwnPropertyDescriptor(value, key);
    if (typeof key !== 'string' || !allowed.has(key)) errors.push(`${path}：不允许字段 ${String(key)}`);
    if (!descriptor || !own(descriptor, 'value')) {errors.push(`${path}：不允许访问器字段`);return false;}
  }
  return true;
}

function convex(points) {
  // All vertices must lie on the same side of every directed edge. Unlike
  // checking consecutive turns alone, this also rejects star/self-crossing input.
  const span = Math.max(...points.map(p => p[0])) - Math.min(...points.map(p => p[0]))
    + Math.max(...points.map(p => p[1])) - Math.min(...points.map(p => p[1]));
  const epsilon = Math.max(1e-12, span * span * 1e-12);
  let orientation = 0;
  for (let index = 0; index < points.length; index++) {
    const a = points[index], b = points[(index + 1) % points.length];
    for (const point of points) {
      const area = cross(a, b, point);
      if (Math.abs(area) <= epsilon) continue;
      const sign = Math.sign(area);
      if (orientation && sign !== orientation) return false;
      orientation = sign;
    }
  }
  return orientation !== 0;
}

function contains(points, point) {
  let sign = 0;
  for (let index = 0; index < points.length; index++) {
    const area = cross(points[index], points[(index + 1) % points.length], point);
    if (Math.abs(area) <= 1e-8) continue;
    if (sign && Math.sign(area) !== sign) return false;
    sign = Math.sign(area);
  }
  return true;
}

function roomWalls(rooms) {
  const edges = new Map();
  for (const room of rooms) for (const [index, a] of room.polygon.entries()) {
    const b = room.polygon[(index + 1) % room.polygon.length];
    const parts = [JSON.stringify(a), JSON.stringify(b)].sort();
    const key = parts.join('|');
    if (!edges.has(key)) edges.set(key, {a, b});
  }
  return [...edges.values()];
}

/** Return bounded field errors; never repair or silently accept unknown input. */
export function validateLayout25d(layout) {
  const errors = [];
  if (!objectFields(layout, ['schemaVersion', 'units', 'rooms', 'walls', 'equipment'], 'layout', errors)) return errors;
  if (layout.schemaVersion !== 1) errors.push('layout.schemaVersion：仅支持版本 1');
  if (!['relative', 'm', 'mm'].includes(layout.units)) errors.push('layout.units：需要 relative、m 或 mm');
  const limit = layout.units === 'mm' ? 10000000 : 10000;
  const dimensionLimit = layout.units === 'mm' ? 1000000 : 1000;
  const minimum = layout.units === 'mm' ? .1 : .0001;
  const point = (value, path) => {
    if (!Array.isArray(value) || value.length !== 2 || !value.every(number => finite(number) && Math.abs(number) <= limit)) {
      errors.push(`${path}：需要两个有限坐标，绝对值不超过 ${limit}`);return false;
    }
    return true;
  };
  const entries = (value, maximum, minimumCount, path) => {
    if (!Array.isArray(value) || value.length < minimumCount || value.length > maximum) {
      errors.push(`${path}：需要 ${minimumCount}～${maximum} 项`);return [];
    }
    return value;
  };
  const identity = (item, path, ids) => {
    if (!validId(item.id)) errors.push(`${path}.id：需要 1～64 个合法 ID 字符`);
    else if (ids.has(item.id)) errors.push(`${path}.id：ID 重复`);
    else ids.add(item.id);
  };
  const rooms = [], roomIds = new Set();
  for (const [index, room] of entries(layout.rooms, 24, 1, 'layout.rooms').entries()) {
    const path = `layout.rooms[${index}]`;
    if (!objectFields(room, ['id', 'name', 'polygon'], path, errors)) continue;
    identity(room, path, roomIds);
    if (!validName(room.name)) errors.push(`${path}.name：需要非空名称，最多 128 字符`);
    if (!Array.isArray(room.polygon) || room.polygon.length < 3 || room.polygon.length > 33) {
      errors.push(`${path}.polygon：需要 3～32 个顶点，可重复首点闭合`);continue;
    }
    if (!room.polygon.map((value, at) => point(value, `${path}.polygon[${at}]`)).every(Boolean)) continue;
    const polygon = pointsOf(room.polygon);
    if (polygon.length < 3 || polygon.length > 32 || new Set(polygon.map(p => JSON.stringify(p))).size !== polygon.length
      || !convex(polygon)) errors.push(`${path}.polygon：需要无重复顶点、非零面积、不自交的凸多边形`);
    else rooms.push({polygon});
  }
  const wallIds = new Set();
  if (own(layout, 'walls')) for (const [index, wall] of entries(layout.walls, 96, 0, 'layout.walls').entries()) {
    const path = `layout.walls[${index}]`;
    if (!objectFields(wall, ['id', 'a', 'b'], path, errors)) continue;
    identity(wall, path, wallIds);
    const validA = point(wall.a, `${path}.a`), validB = point(wall.b, `${path}.b`);
    if (validA && validB && samePoint(wall.a, wall.b)) errors.push(`${path}：墙段长度不能为零`);
  }
  else if (roomWalls(rooms).length > 96) errors.push('layout.rooms：自动生成的墙段超过 96，请提供不超过 96 段的 walls');
  const equipmentIds = new Set();
  for (const [index, item] of entries(layout.equipment, 28, 0, 'layout.equipment').entries()) {
    const path = `layout.equipment[${index}]`;
    if (!objectFields(item, ['id', 'name', 'kind', 'x', 'y', 'width', 'depth', 'height'], path, errors)) continue;
    identity(item, path, equipmentIds);
    if (!validName(item.name)) errors.push(`${path}.name：需要非空名称，最多 128 字符`);
    if (!allowedKinds.has(item.kind)) errors.push(`${path}.kind：仅支持内置 iso*/sc* 图元或 cabinetRow`);
    const validPosition = point([item.x, item.y], path);
    for (const key of ['width', 'depth', ...(own(item, 'height') ? ['height'] : [])])
      if (!finite(item[key]) || item[key] < minimum || item[key] > dimensionLimit)
        errors.push(`${path}.${key}：需要 ${minimum}～${dimensionLimit} 的有限尺寸`);
    if (validPosition && !rooms.some(room => contains(room.polygon, [item.x, item.y])))
      errors.push(`${path}：设备中心不在任何有效房间内`);
  }
  return errors;
}

/** Canonical local JSON; units stay explicit and polygons close implicitly. */
export function normalizeLayout25d(layout) {
  const errors = validateLayout25d(layout);
  if (errors.length) throw new RangeError(errors.join('；'));
  return {schemaVersion: 1, units: layout.units,
    rooms: layout.rooms.map(room => ({id: room.id, name: room.name.trim(), polygon: pointsOf(room.polygon).map(p => [...p])})),
    ...(own(layout, 'walls') ? {walls: layout.walls.map(wall => ({id: wall.id, a: [...wall.a], b: [...wall.b]}))} : {}),
    equipment: layout.equipment.map(item => ({id: item.id, name: item.name.trim(), kind: item.kind,
      x: item.x, y: item.y, width: item.width, depth: item.depth, ...(own(item, 'height') ? {height: item.height} : {})}))};
}

/** Explicit, fictional starting layouts. They do not describe the user's CAD. */
export function createDefaultLayout25d(preset = 'environment') {
  const definitions = {
    environment: {names: ['主变室', '配电室', '电池室'], equipment: [
      ['transformer', '1 号主变', 'isoPowerTransformer', 3, 3, 2, 1.7],
      ['climate', '主变室温度', 'scClimateSensor', 6.3, 4.5, .65, .5],
      ['switchgear', '配电柜排', 'cabinetRow', 11.5, 2, 5.5, 1.1],
      ['sf6', 'SF₆ 探头', 'scSf6Sensor', 12.5, 4.5, .7, .5],
      ['battery', '蓄电池组', 'isoBatteryBank', 19.5, 2.8, 3, 1.8],
      ['fan', '电池室通风', 'isoCoolingFan', 22.5, 4.5, 1.1, .8],
    ]},
    power: {names: ['交流配电室', '直流电源室', '蓄电池室'], equipment: [
      ['ac', '交流配电柜排', 'cabinetRow', 4, 2.5, 5, 1.1],
      ['ats', '交流切换装置', 'scAts', 4, 4.5, 1, .8],
      ['charger', '直流充电屏', 'isoDcCharger', 11, 2.6, 1.5, 1.2],
      ['ups', 'UPS 电源', 'isoUps', 14, 3.8, 1.5, 1.2],
      ['battery', '蓄电池组', 'isoBatteryBank', 19.5, 2.8, 3, 1.8],
      ['cell', '单体电压量测', 'scBatteryCell', 22.5, 4.4, .8, .6],
    ]},
    drainage: {names: ['集水井区', '排水泵房', '辅助设备间'], equipment: [
      ['tank', '集水设施', 'isoWaterTank', 3.5, 3, 2.2, 2],
      ['leak', '高水位监视点', 'scWaterLeak', 6.3, 4.5, .8, .6],
      ['pump1', '1 号排水泵', 'isoWaterPump', 10.5, 3, 1.6, 1.3],
      ['pump2', '2 号排水泵', 'isoWaterPump', 14, 3, 1.6, 1.3],
      ['valve', '排水阀门', 'scValve', 19.2, 3, 1.2, .8],
      ['cabinet', '监视柜排', 'cabinetRow', 21.5, 4.5, 3, 1.1],
    ]},
  };
  if (typeof preset !== 'string' || !own(definitions, preset)) throw new RangeError('未知 2.5D 布局预设');
  const definition = definitions[preset];
  return normalizeLayout25d({schemaVersion: 1, units: 'm',
    rooms: definition.names.map((name, index) => ({id: `room-${index + 1}`, name,
      polygon: [[index * 8, 0], [index * 8 + 7.5, 0], [index * 8 + 7.5, 6], [index * 8, 6]]})),
    equipment: definition.equipment.map(([id, name, kind, x, y, width, depth]) => ({id, name, kind, x, y, width, depth}))});
}

/** Generate editable, unbound display geometry; never save, publish or execute. */
export function createLayout25dScene(projectId, screenId, name, layout, options = {}) {
  if (!validId(projectId) || !validId(screenId) || !validName(name)) throw new RangeError('工程/画面 ID 或名称无效');
  const optionErrors = [];
  if (!objectFields(options, ['wallHeight', 'view'], 'options', optionErrors)) throw new RangeError(optionErrors.join('；'));
  const {wallHeight = 28, view = 'left'} = options;
  if (optionErrors.length || !finite(wallHeight) || wallHeight < 0 || wallHeight > 80 || !['left', 'right'].includes(view))
    throw new RangeError('示意墙高需要 0～80 像素，视角仅支持 left/right，不接受其他选项');
  const data = normalizeLayout25d(layout), factor = data.units === 'mm' ? .001 : 1;
  const projection = ([x, y]) => ({x: (view === 'left' ? x - y : y - x) * Math.sqrt(3) / 2 * factor,
    y: (x + y) / 2 * factor});
  const walls = own(data, 'walls') ? data.walls : roomWalls(data.rooms);
  const equipment = data.equipment.map(item => {
    const footprint = [[item.x - item.width / 2, item.y - item.depth / 2], [item.x + item.width / 2, item.y - item.depth / 2],
      [item.x + item.width / 2, item.y + item.depth / 2], [item.x - item.width / 2, item.y + item.depth / 2]].map(projection);
    const center = projection([item.x, item.y]), bottom = Math.max(...footprint.map(p => p.y));
    const width = Math.max(...footprint.map(p => p.x)) - Math.min(...footprint.map(p => p.x));
    const ratio = stationSymbolMap.has(item.kind) ? 108 / 120 : 200 / 240;
    // A cabinet row gets taller from its cross-section, never from the row's
    // total length. Explicit input heights remain in the layout's own units.
    const height = item.height !== undefined ? item.height * factor : item.kind === 'cabinetRow'
      ? Math.min(item.width, item.depth) * factor * 1.5 : width * ratio;
    return {item, footprint, center, bottom, width, height};
  });
  const extent = [...data.rooms.flatMap(room => room.polygon.map(projection)), ...walls.flatMap(wall => [projection(wall.a), projection(wall.b)]),
    ...equipment.flatMap(e => [...e.footprint, {x: e.center.x - e.width / 2, y: e.bottom - e.height},
      {x: e.center.x + e.width / 2, y: e.bottom}])];
  const minX = Math.min(...extent.map(p => p.x)), maxX = Math.max(...extent.map(p => p.x));
  const minY = Math.min(...extent.map(p => p.y)), maxY = Math.max(...extent.map(p => p.y));
  const scale = Math.min(836 / Math.max(.000001, maxX - minX), (536 - wallHeight) / Math.max(.000001, maxY - minY));
  const offsetX = 580 - (minX + maxX) / 2 * scale, offsetY = 242 + wallHeight + 12 - minY * scale;
  const locate = p => ({x: p.x * scale + offsetX, y: p.y * scale + offsetY});
  const scene = {...createScene(projectId, screenId, name.trim()), width: 1600, height: 960, background: '#f3f6fa'};
  const add = (kind, x, y, width, height, fields = {}) => {
    const element = {...createElement(kind, x, y), width: Math.max(1, width), height: Math.max(1, height),
      layer: scene.elements.length, ...fields};
    scene.elements.push(element);return element;
  };
  const text = (x, y, width, height, value, fields = {}) => add('text', x, y, width, height, {text: value, stroke: '#334155', ...fields});
  const box = (x, y, width, height, fields = {}) => add('roundRectangle', x, y, width, height,
    {cornerRadius: 3, fill: '#ffffff', stroke: '#dbe3ed', strokeWidth: 1, ...fields});
  const polygon = (points, fields) => {
    const x = Math.min(...points.map(p => p.x)), y = Math.min(...points.map(p => p.y));
    const width = Math.max(...points.map(p => p.x)) - x, height = Math.max(...points.map(p => p.y)) - y;
    return add('polygon', x, y, width, height, {points: points.map(p => ({x: p.x - x, y: p.y - y})), ...fields});
  };
  const group = () => createElement('rectangle').id;
  const slot = (key, label, property, unit = '', decimals = 1) => ({key, label: short(label, 120), property, unit, decimals});
  add('rectangle', 0, 0, 1600, 112, {fill: '#172b46', stroke: 'none', strokeWidth: 0});
  text(40, 19, 1510, 43, name.trim(), {stroke: '#ffffff'});
  text(40, 69, 1510, 24, '2.5D 布局示意 · 位置来自本地布局 · 高度为示意 · 点位待绑定', {stroke: '#cbd5e1'});
  box(40, 150, 1080, 694);box(1148, 150, 412, 694);
  text(64, 172, 1026, 32, '房间与设备布置');
  text(64, 210, 1026, 24, `${data.rooms.length} 个房间 · ${data.equipment.length} 个设备 · ${data.units === 'relative' ? '相对单位' : data.units} · 图形可继续编辑`, {stroke: '#64748b'});
  text(1172, 174, 364, 30, '独立量测 / 待绑定');
  const roomGroups = data.rooms.map(() => group());
  data.rooms.forEach((room, index) => {
    polygon(room.polygon.map(projection).map(locate), {fill: ['#e5eef4', '#edf0e8', '#eeeaf4'][index % 3], stroke: '#94a3b8',
      strokeWidth: 1.5, groupId: roomGroups[index]});
  });
  if (wallHeight > 0) [...walls].sort((a, b) => projection(a.a).y + projection(a.b).y - projection(b.a).y - projection(b.b).y).forEach(wall => {
    const a = locate(projection(wall.a)), b = locate(projection(wall.b));
    // Walls remain shallow display faces. They do not encode room/asset topology.
    polygon([a, b, {x: b.x, y: b.y - wallHeight}, {x: a.x, y: a.y - wallHeight}],
      {fill: a.x < b.x ? '#d6dfe8' : '#bdcbd8', stroke: '#879bad', strokeWidth: 1});
  });
  const roomLabels = data.rooms.map((room, index) => {
    const point = projection([room.polygon.reduce((sum, p) => sum + p[0], 0) / room.polygon.length,
      room.polygon.reduce((sum, p) => sum + p[1], 0) / room.polygon.length]);
    return {room, index, point: locate(point)};
  });
  for (const {room, index, point} of roomLabels) text(point.x - 100, point.y - 12, 200, 24, short(room.name, 18),
    {stroke: '#526c80', groupId: roomGroups[index]});
  equipment.sort((a, b) => a.bottom - b.bottom).forEach(e => {
    const index = data.equipment.findIndex(item => item.id === e.item.id), groupId = group();
    const footprint = e.footprint.map(locate), center = locate(e.center), bottom = e.bottom * scale + offsetY;
    const width = Math.max(1, e.width * scale), height = Math.max(1, e.height * scale);
    if (e.item.kind === 'cabinetRow') {
      const top = footprint.map(p => ({x: p.x, y: p.y - height}));
      polygon([footprint[1], footprint[2], top[2], top[1]], {fill: '#7996ad', stroke: '#526c80', strokeWidth: 1, groupId});
      polygon([footprint[2], footprint[3], top[3], top[2]], {fill: '#9ab0c2', stroke: '#526c80', strokeWidth: 1, groupId});
      polygon(top, {fill: '#d8e4ed', stroke: '#526c80', strokeWidth: 1, groupId});
    } else {
      const property = stationSymbolMap.get(e.item.kind)?.bindingProperty || 'state';
      const bindingSlot = slot(`equipment-${index + 1}`, e.item.name, property, '', property === 'state' ? 0 : 2);
      add(e.item.kind, center.x - width / 2, bottom - height, width, height, {groupId, bindingSlot});
      text(center.x - 90, bottom + 24, 180, 20, property === 'state' ? '待绑定' : '—', {stroke: '#64748b', groupId, bindingSlot});
    }
    text(center.x - 100, bottom + 2, 200, 22, short(e.item.name, 18), {groupId});
  });
  const first = data.rooms[0], second = data.rooms[1] || first, third = data.rooms[2] || first;
  const readings = [[first, '温度', '°C'], [first, '湿度', '%'], [second, '温度', '°C'], [third, '温度', '°C']];
  readings.forEach(([room, label, unit], index) => {
    const y = 226 + index * 132, groupId = group(), bindingSlot = slot(`room-reading-${index + 1}`, `${room.name}${label}`, 'value', unit, 1);
    box(1172, y, 364, 110, {fill: '#f7f9fc', groupId});
    text(1188, y + 10, 332, 24, `${short(room.name, 18)} · ${label}`, {stroke: '#64748b', groupId});
    add('value', 1188, y + 42, 332, 48, {text: `— ${unit}`, groupId, bindingSlot});
  });
  text(1172, 773, 364, 24, '量测分别绑定授权逻辑点', {stroke: '#64748b'});
  text(40, 881, 1518, 28, '静态布局不表示现场在线、带电或设备开合；不含真实点值、告警规则或控制动作。', {stroke: '#64748b'});
  text(40, 919, 1518, 24, '生成后继续编辑并保存草稿；生效须经工程检查与发布。原始布局可另存本地 JSON。', {stroke: '#64748b'});
  const errors = validateScene(scene), slots = new Set(scene.elements.filter(e => e.bindingSlot).map(e => e.bindingSlot.key));
  if (errors.length || slots.size > 32 || scene.elements.length > 2000 || new TextEncoder().encode(JSON.stringify(scene)).length > 2097152)
    throw new RangeError(`生成场景未通过容量或格式校验：${errors.slice(0, 3).join('；')}`);
  return scene;
}
