// Bounded ASCII DXF geometry reader. It never executes CAD, resolves URLs, or
// infers rooms, point identities, equipment state, or real building heights.
export const cadDxfLimits = Object.freeze({
  maxFileBytes: 80 * 1024 * 1024, maxExpandedEntities: 200000, maxSourceEntities: 400000,
  maxGroupPairs: 6000000, maxExpandedGroupPairs: 6000000, maxExpandedCharacters: 160 * 1024 * 1024,
  maxGroupsPerEntity: 65536, maxBlockDepth: 8,
  maxSegments: 8000, maxPolygons: 1000, maxTexts: 2000, maxPolygonPoints: 2048, maxOutputPoints: 100000,
  maxLayers: 2048, maxBlocks: 8192, maxWarnings: 32, maxTextLength: 2048, maxRawTextLength: 8192,
  maxCoordinate: 1e12,
});

export class CadDxfError extends Error {
  constructor(code, message, details = []) {
    super(message); this.name = 'CadDxfError'; this.code = code; this.details = details;
  }
}
const fail = (code, message) => { throw new CadDxfError(code, message); };
const supported = new Set(['LINE', 'LWPOLYLINE', 'TEXT', 'MTEXT', 'CIRCLE', 'ARC', 'INSERT']);
const finite = value => typeof value === 'number' && Number.isFinite(value) && Math.abs(value) <= cadDxfLimits.maxCoordinate;
const validPoint = point => Array.isArray(point) && point.length === 2 && point.every(finite);
const validBounds = value => Array.isArray(value) && value.length === 4 && value.every(finite)
  && value[0] <= value[2] && value[1] <= value[3];
const validLayer = value => typeof value === 'string' && value.length > 0 && value.length <= 128 && !/[\x00-\x1f]/.test(value);
const warning = (set, value) => { if (set.size < cadDxfLimits.maxWarnings) set.add(value); };

function checkFile(text) {
  if (typeof text !== 'string' || !text.trim()) fail('CAD_INPUT_INVALID', '需要非空 ASCII DXF 文本。');
  if (text.length > cadDxfLimits.maxFileBytes) fail('CAD_FILE_LIMIT', 'DXF 文件超过 80 MiB。');
  let bytes = 0;
  for (let index = 0; index < text.length; index++) {
    const code = text.charCodeAt(index);
    if (code < 128) bytes++;
    else if (code < 2048) bytes += 2;
    else if (code >= 0xd800 && code <= 0xdbff && text.charCodeAt(index + 1) >= 0xdc00 && text.charCodeAt(index + 1) <= 0xdfff) {
      bytes += 4; index++;
    } else bytes += 3;
    if (bytes > cadDxfLimits.maxFileBytes) fail('CAD_FILE_LIMIT', 'DXF 文件超过 80 MiB。');
  }
  if (text.startsWith('AutoCAD Binary DXF') || text.includes('\0'))
    fail('CAD_BINARY_UNSUPPORTED', '只接受 ASCII DXF；请先用 CAD 工具转换二进制 DXF 或 DWG。');
  if (text.includes('\ufffd')) fail('CAD_ENCODING_INVALID', 'DXF 含无法解码的字符；请转换为 UTF-8 ASCII DXF。');
}

function* records(text, start = 0, end = text.length, expandedWork) {
  let at = start, current, pairs = 0;
  const read = () => {
    if (at >= end) return undefined;
    const stop = text.indexOf('\n', at), next = stop < 0 || stop >= end ? end : stop;
    let value = text.slice(at, next); at = next === end ? end : next + 1;
    if (value.endsWith('\r')) value = value.slice(0, -1);
    return value;
  };
  while (at < end) {
    const offset = at, codeLine = read();
    if (!codeLine.trim() && at === end) break;
    if (!/^\s*\d{1,4}\s*$/.test(codeLine)) fail('CAD_DXF_INVALID', `DXF 组码格式错误，位置 ${offset}。`);
    const code = Number(codeLine), value = read();
    if (code > 1071 || value === undefined) fail('CAD_DXF_INVALID', 'DXF 组码和值必须完整配对。');
    if (++pairs > cadDxfLimits.maxGroupPairs) fail('CAD_GROUP_LIMIT', 'DXF 组码数量超过解析上限。');
    if (expandedWork) {
      if (++expandedWork.pairs > cadDxfLimits.maxExpandedGroupPairs)
        fail('CAD_EXPANDED_GROUP_LIMIT', '本次 CAD 范围计算和块展开合计超过 6000000 组码；请裁剪原图或减少重复块。');
      expandedWork.characters += at - offset;
      if (expandedWork.characters > cadDxfLimits.maxExpandedCharacters)
        fail('CAD_EXPANDED_CHARACTER_LIMIT', '本次 CAD 范围计算和块展开合计读取超过 160 Mi 字符；请裁剪原图或减少重复块。');
    }
    if (code === 0) {
      if (current) { current.end = offset; yield current; }
      const type = value.trim().toUpperCase();
      if (!/^[A-Z0-9_]{1,64}$/.test(type)) fail('CAD_DXF_INVALID', 'DXF 实体类型不合法。');
      current = {type, pairs: [], start: offset, end: at,
        retain: supported.has(type) || ['SECTION', 'BLOCK', 'LAYER'].includes(type), rawTextLength: 0};
    } else if (current) {
      if (current.type === 'TEXT' && code === 1 || current.type === 'MTEXT' && (code === 1 || code === 3)) {
        current.rawTextLength += value.length;
        if (current.rawTextLength > cadDxfLimits.maxRawTextLength)
          fail('CAD_RAW_TEXT_LIMIT', '单条 CAD 原始文字超过 8192 字符；请缩短文字后导入。');
      }
      // Proxy/HATCH payloads can be enormous. Scan their group pairs within the
      // file budget, retaining only the layer needed for an explicit warning.
      if (current.retain) {
        if (current.pairs.length >= cadDxfLimits.maxGroupsPerEntity) fail('CAD_ENTITY_GROUP_LIMIT', '单个 DXF 实体的组码数量超过上限。');
        current.pairs.push([code, value]);
      } else if (code === 8 && !current.pairs.length) current.pairs.push([code, value]);
    } else if (code !== 999) fail('CAD_DXF_INVALID', 'DXF 缺少 SECTION 起始记录。');
  }
  if (current) { current.end = end; yield current; }
}
const first = (record, code, fallback) => record.pairs.find(pair => pair[0] === code)?.[1] ?? fallback;
const num = (record, code, fallback = 0) => {
  const raw = first(record, code, undefined), value = raw === undefined ? fallback : Number(raw);
  if (raw !== undefined && !raw.trim() || !finite(value)) fail('CAD_COORDINATE_INVALID', `DXF ${record.type} 的 ${code} 组需要有界有限数值。`);
  return value;
};
const name = (record, code, fallback = '') => first(record, code, fallback).trim();

function unitInfo(record, warnings) {
  const index = record.pairs.findIndex(pair => pair[0] === 9 && pair[1].trim() === '$INSUNITS');
  const value = index >= 0 ? Number(record.pairs[index + 1]?.[1]) : 0;
  if (!Number.isInteger(value) || value < 0 || value > 24) fail('CAD_UNITS_INVALID', 'DXF INSUNITS 单位码不合法。');
  if (value === 0) { warning(warnings, '原图未声明长度单位；保留相对 CAD 比例，不推断真实尺寸或高度。'); return {units: 'relative', scale: 1}; }
  if (value === 4) return {units: 'mm', scale: 1};
  if (value === 6) return {units: 'm', scale: 1};
  const metres = {1: .0254, 2: .3048, 3: 1609.344, 5: .01, 7: 1000, 8: 2.54e-8, 9: 2.54e-5,
    10: .9144, 11: 1e-10, 12: 1e-9, 13: 1e-6, 14: .1, 15: 10, 16: 100, 17: 1e9,
    18: 149597870700, 19: 9460730472580800, 20: 30856775814913670,
    21: 1200 / 3937, 22: 100 / 3937, 23: 3600 / 3937, 24: 6336000 / 3937};
  warning(warnings, `原图长度单位 INSUNITS=${value} 已换算为米。`);
  return {units: 'm', scale: metres[value]};
}

function indexDxf(text) {
  checkFile(text);
  let section, activeBlock, entities, eof = false, sourceCount = 0, unit = {units: 'relative', scale: 1};
  const blocks = new Map(), layers = new Map(), types = new Map(), warnings = new Set();
  const countLayer = layer => {
    if (!validLayer(layer)) fail('CAD_LAYER_INVALID', 'DXF 图层名需要 1～128 个可显示字符。');
    if (!layers.has(layer) && layers.size >= cadDxfLimits.maxLayers) fail('CAD_LAYER_LIMIT', 'DXF 图层数量超过上限。');
    layers.set(layer, (layers.get(layer) || 0) + 1);
  };
  for (const record of records(text)) {
    if (eof) fail('CAD_DXF_INVALID', 'EOF 后存在额外 DXF 记录。');
    if (record.type === 'SECTION') {
      if (section) fail('CAD_DXF_INVALID', 'DXF SECTION 不允许嵌套。');
      section = name(record, 2);
      if (section === 'HEADER') unit = unitInfo(record, warnings);
      if (section === 'ENTITIES') {
        if (entities) fail('CAD_DXF_INVALID', 'DXF ENTITIES 段重复。');
        entities = {start: record.end};
      }
      continue;
    }
    if (record.type === 'ENDSEC') {
      if (!section || activeBlock) fail('CAD_DXF_INVALID', 'DXF 段或 BLOCK 没有完整结束。');
      if (section === 'ENTITIES') entities.end = record.start;
      section = undefined; continue;
    }
    if (record.type === 'EOF') {
      if (section) fail('CAD_DXF_INVALID', 'DXF 缺少 ENDSEC。');
      eof = true; continue;
    }
    if (!section) fail('CAD_DXF_INVALID', 'DXF 实体必须位于 SECTION 中。');
    if (section === 'TABLES' && record.type === 'LAYER') {
      const layer = name(record, 2);
      if (!validLayer(layer)) fail('CAD_LAYER_INVALID', 'DXF 图层名不合法。');
      if (!layers.has(layer)) {
        if (layers.size >= cadDxfLimits.maxLayers) fail('CAD_LAYER_LIMIT', 'DXF 图层数量超过上限。');
        layers.set(layer, 0);
      }
    }
    if (section === 'BLOCKS' && record.type === 'BLOCK') {
      if (activeBlock) fail('CAD_DXF_INVALID', 'DXF BLOCK 不允许嵌套定义。');
      const blockName = name(record, 2).toUpperCase();
      if (!blockName || blockName.length > 256 || blocks.has(blockName)) fail('CAD_BLOCK_INVALID', 'DXF BLOCK 名称缺失、重复或过长。');
      if (blocks.size >= cadDxfLimits.maxBlocks) fail('CAD_BLOCK_LIMIT', 'DXF BLOCK 数量超过上限。');
      activeBlock = {name: blockName, start: record.end, base: [num(record, 10), num(record, 20)],
        external: Boolean(num(record, 70) & 12)};
      if (activeBlock.external) warning(warnings, '外部参照 BLOCK 不展开，也不读取外部文件或网络资源。');
      blocks.set(blockName, activeBlock); continue;
    }
    if (section === 'BLOCKS' && record.type === 'ENDBLK') {
      if (!activeBlock) fail('CAD_DXF_INVALID', 'ENDBLK 缺少 BLOCK。');
      activeBlock.end = record.start; activeBlock = undefined; continue;
    }
    if (section === 'ENTITIES' || section === 'BLOCKS' && activeBlock) {
      if (++sourceCount > cadDxfLimits.maxSourceEntities) fail('CAD_SOURCE_ENTITY_LIMIT', '源 DXF 实体定义超过 400000；请先在 CAD 中裁剪。');
      countLayer(name(record, 8, '0'));
      types.set(record.type, (types.get(record.type) || 0) + 1);
    }
  }
  if (!eof || section || activeBlock || !entities || entities.end === undefined)
    fail('CAD_DXF_INVALID', 'DXF 缺少完整的 ENTITIES / ENDSEC / EOF。');
  if (!warnings.size && unit.units === 'relative') warning(warnings, '原图未声明长度单位；保留相对 CAD 比例，不推断真实尺寸或高度。');
  const missing = [...types].filter(([type]) => !supported.has(type));
  if (missing.length) warning(warnings, `未支持的实体会跳过，不代表已完整转换：${missing.slice(0, 24).map(([type, count]) => `${type} (${count})`).join('、')}${missing.length > 24 ? `；另 ${missing.length - 24} 类未支持实体。` : ''}`);
  return {blocks, layers, entities, warnings, ...unit, entityCount: sourceCount};
}

/** Counts include block definitions; they describe source content, not runtime devices. */
export function listCadDxfLayers(text) {
  const index = indexDxf(text);
  return {schemaVersion: 1, units: index.units, layers: [...index.layers].map(([name, count]) => ({name, count})),
    entityCount: index.entityCount, warnings: [...index.warnings]};
}

const transform = (matrix, point) => {
  const output = [matrix[0] * point[0] + matrix[2] * point[1] + matrix[4], matrix[1] * point[0] + matrix[3] * point[1] + matrix[5]];
  if (!validPoint(output)) fail('CAD_COORDINATE_INVALID', '变换后的 CAD 坐标超出有界有限范围。');
  return output;
};
const compose = (a, b) => [a[0] * b[0] + a[2] * b[1], a[1] * b[0] + a[3] * b[1],
  a[0] * b[2] + a[2] * b[3], a[1] * b[2] + a[3] * b[3],
  a[0] * b[4] + a[2] * b[5] + a[4], a[1] * b[4] + a[3] * b[5] + a[5]];
const unionBounds = (bounds, points) => {
  for (const [x, y] of points) {
    bounds[0] = Math.min(bounds[0], x); bounds[1] = Math.min(bounds[1], y);
    bounds[2] = Math.max(bounds[2], x); bounds[3] = Math.max(bounds[3], y);
  }
};
const intersects = (a, b) => !b || a[0] <= b[2] && a[2] >= b[0] && a[1] <= b[3] && a[3] >= b[1];
const pointInside = (p, bounds) => !bounds || p[0] >= bounds[0] && p[0] <= bounds[2] && p[1] >= bounds[1] && p[1] <= bounds[3];
const corners = b => [[b[0], b[1]], [b[2], b[1]], [b[2], b[3]], [b[0], b[3]]];

function insertion(record, block) {
  const angle = num(record, 50) * Math.PI / 180, sx = num(record, 41, 1), sy = num(record, 42, 1);
  if (!sx || !sy || Math.abs(sx) > 1e6 || Math.abs(sy) > 1e6) fail('CAD_INSERT_INVALID', 'INSERT 的二维比例需要非零且绝对值不超过 1000000。');
  if (num(record, 70, 1) !== 1 || num(record, 71, 1) !== 1)
    fail('CAD_INSERT_ARRAY_UNSUPPORTED', '阵列 INSERT 尚未支持；请在 CAD 中展开阵列后再导入。');
  const a = Math.cos(angle) * sx, b = Math.sin(angle) * sx, c = -Math.sin(angle) * sy, d = Math.cos(angle) * sy;
  return [a, b, c, d, num(record, 10) - a * block.base[0] - c * block.base[1],
    num(record, 20) - b * block.base[0] - d * block.base[1]];
}

function plainCadText(value, multiline) {
  // Bound the original string before joins/format decoding. Format parsing below
  // advances monotonically; a run of incomplete \\S tokens cannot backtrack.
  if (value.length > cadDxfLimits.maxRawTextLength) fail('CAD_RAW_TEXT_LIMIT', '单条 CAD 原始文字超过 8192 字符。');
  let result = value.replace(/\\U\+([0-9a-f]{4})/gi, (_, code) => String.fromCharCode(parseInt(code, 16)))
    .replace(/%%d/gi, '°').replace(/%%p/gi, '±').replace(/%%c/gi, 'Ø').replace(/%%[uo]/gi, '');
  if (multiline) {
    const semicolon = new Int32Array(result.length + 1); let next = -1;
    for (let index = result.length; index >= 0; index--) {
      if (result[index] === ';') next = index;
      semicolon[index] = next;
    }
    const parts = [];
    for (let index = 0; index < result.length;) {
      const char = result[index];
      if (char !== '\\') {
        if (char !== '{' && char !== '}') parts.push(char);
        index++; continue;
      }
      const code = result[index + 1];
      if (code === 'P') { parts.push('\n'); index += 2; }
      else if (code === '~') { parts.push(' '); index += 2; }
      else if (code === '\\' || code === '{' || code === '}') { parts.push(code); index += 2; }
      else if (code && 'LlOoKk'.includes(code)) index += 2;
      else if (code && ('AaCcFfHhQqTtWw'.includes(code) || code === 'S') && semicolon[index + 2] >= 0) {
        const stop = semicolon[index + 2];
        if (code === 'S') parts.push(result.slice(index + 2, stop).replace(/[\^#]/g, '/'));
        index = stop + 1;
      } else { parts.push(char); index++; }
    }
    result = parts.join('');
  }
  result = result.replace(/[\x00-\x08\x0b\x0c\x0e-\x1f]/g, '').trim();
  if (result.length > cadDxfLimits.maxTextLength) fail('CAD_TEXT_LIMIT', '单条 CAD 文字超过 2048 字符。');
  return result;
}

function localGeometry(record, warnings) {
  const nx = num(record, 210), ny = num(record, 220), nz = num(record, 230, 1);
  if (Math.abs(nx) > 1e-9 || Math.abs(ny) > 1e-9 || Math.abs(nz - 1) > 1e-9) {
    warning(warnings, '非默认挤出方向的实体未投影；请在 CAD 中转为 XY 平面。'); return undefined;
  }
  if (Math.abs(num(record, 30)) > 1e-6 || Math.abs(num(record, 38)) > 1e-6)
    warning(warnings, '仅保留 XY 平面几何；原图 Z / elevation 不作为真实楼层或设备高度。');
  if (record.type === 'LINE') return {type: 'line', points: [[num(record, 10), num(record, 20)], [num(record, 11), num(record, 21)]]};
  if (record.type === 'TEXT' || record.type === 'MTEXT') {
    let rawLength = 0; const chunks = [];
    for (const [code, value] of record.pairs) if (code === 1 || record.type === 'MTEXT' && code === 3) {
      rawLength += value.length;
      if (rawLength > cadDxfLimits.maxRawTextLength) fail('CAD_RAW_TEXT_LIMIT', '单条 CAD 原始文字超过 8192 字符。');
      chunks.push(value);
      if (record.type === 'TEXT') break;
    }
    const text = chunks.join('');
    return {type: 'text', points: [[num(record, 10), num(record, 20)]], text: plainCadText(text, record.type === 'MTEXT')};
  }
  if (record.type === 'CIRCLE' || record.type === 'ARC') {
    const x = num(record, 10), y = num(record, 20), radius = num(record, 40);
    if (radius <= 0) fail('CAD_CIRCLE_INVALID', 'CAD 圆或圆弧的半径必须大于 0。');
    const start = record.type === 'CIRCLE' ? 0 : num(record, 50), end = record.type === 'CIRCLE' ? 360 : num(record, 51);
    const sweep = record.type === 'CIRCLE' ? 360 : ((end - start) % 360 + 360) % 360 || (end !== start ? 360 : 0);
    if (!sweep) { warning(warnings, '原图含零角度圆弧，已明确跳过退化几何。'); return undefined; }
    const count = Math.max(2, Math.ceil(sweep / 7.5));
    const points = Array.from({length: record.type === 'CIRCLE' ? count : count + 1}, (_, index) => {
      const angle = (start + sweep * index / count) * Math.PI / 180;
      return [x + radius * Math.cos(angle), y + radius * Math.sin(angle)];
    });
    warning(warnings, '圆、圆弧及多段线曲段按有界折线近似，仅用于监控平面底图。');
    return {type: record.type === 'CIRCLE' ? 'polygon' : 'polyline', points};
  }
  if (record.type === 'LWPOLYLINE') {
    const vertices = [];
    for (const [code, value] of record.pairs) {
      if ([10, 20, 42].includes(code) && (!value.trim() || !Number.isFinite(Number(value))))
        fail('CAD_POLYLINE_INVALID', '多段线顶点组码需要有限数值。');
      if (code === 10) vertices.push({x: Number(value), y: undefined, bulge: 0});
      else if (code === 20 || code === 42) {
        if (!vertices.length) fail('CAD_POLYLINE_INVALID', '多段线顶点组码顺序错误。');
        vertices.at(-1)[code === 20 ? 'y' : 'bulge'] = Number(value);
      }
    }
    if (vertices.length < 2 || vertices.length > cadDxfLimits.maxPolygonPoints
      || vertices.some(v => !finite(v.x) || !finite(v.y) || !Number.isFinite(v.bulge)))
      fail('CAD_POLYLINE_INVALID', '多段线需要 2～2048 个有界二维顶点。');
    if (num(record, 90, vertices.length) !== vertices.length) fail('CAD_POLYLINE_INVALID', '多段线声明的顶点数与内容不符。');
    const closed = Boolean(num(record, 70) & 1), points = [], edges = closed ? vertices.length : vertices.length - 1;
    for (let index = 0; index < edges; index++) {
      const a = vertices[index], b = vertices[(index + 1) % vertices.length];
      points.push([a.x, a.y]);
      if (a.bulge) {
        const dx = b.x - a.x, dy = b.y - a.y, length = Math.hypot(dx, dy);
        if (!length || Math.abs(a.bulge) > 1e6) fail('CAD_POLYLINE_INVALID', '多段线曲段需要非重合端点及有界 bulge。');
        const offset = length * (1 - a.bulge * a.bulge) / (4 * a.bulge);
        const cx = (a.x + b.x) / 2 - dy / length * offset, cy = (a.y + b.y) / 2 + dx / length * offset;
        const sweep = 4 * Math.atan(a.bulge), start = Math.atan2(a.y - cy, a.x - cx), radius = Math.hypot(a.x - cx, a.y - cy);
        const count = Math.max(2, Math.ceil(Math.abs(sweep) / (Math.PI / 24)));
        for (let part = 1; part < count; part++) points.push([cx + radius * Math.cos(start + sweep * part / count), cy + radius * Math.sin(start + sweep * part / count)]);
        warning(warnings, '圆、圆弧及多段线曲段按有界折线近似，仅用于监控平面底图。');
      }
      if (points.length > cadDxfLimits.maxPolygonPoints) fail('CAD_POLYGON_POINT_LIMIT', '展开后的单个多段线超过 2048 顶点。');
    }
    if (!closed) points.push([vertices.at(-1).x, vertices.at(-1).y]);
    return {type: closed ? 'polygon' : 'polyline', points};
  }
  return undefined;
}

function clipLine(a, b, bounds) {
  if (!bounds) return [a, b];
  const dx = b[0] - a[0], dy = b[1] - a[1]; let lower = 0, upper = 1;
  const p = [-dx, dx, -dy, dy], q = [a[0] - bounds[0], bounds[2] - a[0], a[1] - bounds[1], bounds[3] - a[1]];
  for (let index = 0; index < 4; index++) {
    if (p[index] === 0) { if (q[index] < 0) return undefined; }
    else {
      const ratio = q[index] / p[index];
      if (p[index] < 0) lower = Math.max(lower, ratio); else upper = Math.min(upper, ratio);
      if (lower > upper) return undefined;
    }
  }
  return [[a[0] + lower * dx, a[1] + lower * dy], [a[0] + upper * dx, a[1] + upper * dy]];
}
function clipPolygon(points, bounds) {
  if (!bounds) return points;
  let output = points;
  for (const [axis, boundary, greater] of [[0, bounds[0], true], [0, bounds[2], false], [1, bounds[1], true], [1, bounds[3], false]]) {
    const input = output; output = [];
    const inside = point => greater ? point[axis] >= boundary : point[axis] <= boundary;
    if (!input.length) break;
    let a = input.at(-1);
    for (const b of input) {
      if (inside(a) !== inside(b)) {
        const ratio = (boundary - a[axis]) / (b[axis] - a[axis]);
        const crossing = [a[0] + ratio * (b[0] - a[0]), a[1] + ratio * (b[1] - a[1])];
        crossing[axis] = boundary; output.push(crossing);
      }
      if (inside(b)) output.push(b);
      a = b;
    }
  }
  return output;
}

/** Units are applied before bounds filtering: bounds use returned plan units. */
export function parseCadDxf(text, options = {}) {
  if (!options || typeof options !== 'object' || Array.isArray(options) || Object.keys(options).some(key => !['layers', 'bounds'].includes(key)))
    fail('CAD_FILTER_INVALID', 'CAD 筛选只接受 layers 和 bounds。');
  if (options.layers !== undefined && (!Array.isArray(options.layers) || !options.layers.length
    || options.layers.length > cadDxfLimits.maxLayers || options.layers.some(layer => !validLayer(layer))))
    fail('CAD_FILTER_INVALID', '请选择至少一个合法图层。');
  if (options.bounds !== undefined && (!validBounds(options.bounds) || options.bounds[0] === options.bounds[2] || options.bounds[1] === options.bounds[3]))
    fail('CAD_FILTER_INVALID', 'CAD 范围需要有面积的 [xMin,yMin,xMax,yMax]。');
  const index = indexDxf(text), warnings = new Set(index.warnings), selected = options.layers ? new Set(options.layers) : undefined;
  if (selected && [...selected].some(layer => !index.layers.has(layer))) fail('CAD_FILTER_INVALID', '筛选中存在原图没有的图层。');
  const segments = [], polygons = [], texts = [], emittedLayers = new Map(), bounds = [Infinity, Infinity, -Infinity, -Infinity];
  const blockBounds = new Map(), expandedWork = {pairs: 0, characters: 0}; let visits = 0, boundReads = 0, outputPoints = 0;
  const reservePoints = count => {
    outputPoints += count;
    if (outputPoints > cadDxfLimits.maxOutputPoints) fail('CAD_OUTPUT_POINT_LIMIT', '平面几何合计超过 100000 顶点；请缩小范围或图层。');
  };
  const blockExtent = (block, stack) => {
    if (block.external) return undefined;
    if (stack.includes(block.name)) fail('CAD_BLOCK_CYCLE', 'CAD BLOCK 包含循环引用。');
    if (stack.length >= cadDxfLimits.maxBlockDepth) fail('CAD_BLOCK_DEPTH_LIMIT', 'CAD BLOCK 嵌套超过 8 层。');
    if (blockBounds.has(block.name)) return blockBounds.get(block.name);
    const box = [Infinity, Infinity, -Infinity, -Infinity];
    for (const record of records(text, block.start, block.end, expandedWork)) {
      if (++boundReads > cadDxfLimits.maxSourceEntities * 2) fail('CAD_BLOCK_READ_LIMIT', 'CAD 块范围计算超过有界读取预算。');
      if (record.type === 'INSERT') {
        const child = index.blocks.get(name(record, 2).toUpperCase());
        if (!child) fail('CAD_BLOCK_MISSING', `INSERT 引用不存在的 BLOCK：${name(record, 2)}。`);
        const childBox = blockExtent(child, [...stack, block.name]);
        if (childBox) unionBounds(box, corners(childBox).map(point => transform(insertion(record, child), point)));
      } else {
        const shape = supported.has(record.type) ? localGeometry(record, warnings) : undefined;
        if (shape) unionBounds(box, shape.points);
      }
    }
    const result = Number.isFinite(box[0]) ? box : undefined;
    blockBounds.set(block.name, result); return result;
  };
  const emit = (shape, matrix, layer) => {
    const points = shape.points.map(point => transform(matrix, point)); let added = false;
    if (shape.type === 'text') {
      if (shape.text && pointInside(points[0], options.bounds)) {
        if (texts.length >= cadDxfLimits.maxTexts) fail('CAD_TEXT_COUNT_LIMIT', '筛选结果超过 2000 条文字；请缩小范围或图层。');
        reservePoints(1); texts.push({text: shape.text, x: points[0][0], y: points[0][1], layer}); unionBounds(bounds, [points[0]]); added = true;
      }
    } else if (shape.type === 'polygon') {
      const clipped = clipPolygon(points, options.bounds);
      if (clipped.length >= 3) {
        if (polygons.length >= cadDxfLimits.maxPolygons) fail('CAD_POLYGON_LIMIT', '筛选结果超过 1000 个闭合图形；请缩小范围或图层。');
        if (clipped.length > cadDxfLimits.maxPolygonPoints) fail('CAD_POLYGON_POINT_LIMIT', '裁剪后的闭合图形超过顶点上限。');
        reservePoints(clipped.length); polygons.push({points: clipped, layer}); unionBounds(bounds, clipped); added = true;
      }
    } else {
      for (let part = 1; part < points.length; part++) {
        const clipped = clipLine(points[part - 1], points[part], options.bounds);
        if (!clipped || clipped[0][0] === clipped[1][0] && clipped[0][1] === clipped[1][1]) continue;
        if (segments.length >= cadDxfLimits.maxSegments) fail('CAD_SEGMENT_LIMIT', '筛选结果超过 8000 条线段；请缩小范围或图层。');
        reservePoints(2); segments.push({a: clipped[0], b: clipped[1], layer}); unionBounds(bounds, clipped); added = true;
      }
    }
    if (added) emittedLayers.set(layer, (emittedLayers.get(layer) || 0) + 1);
  };
  const walk = (start, end, matrix, inheritedLayer, stack) => {
    for (const record of records(text, start, end, expandedWork)) {
      if (++visits > cadDxfLimits.maxExpandedEntities) fail('CAD_ENTITY_LIMIT', '本次解析及块展开超过 200000 实体；请先裁剪原图或缩小范围。');
      const sourceLayer = name(record, 8, '0'), layer = sourceLayer === '0' && inheritedLayer ? inheritedLayer : sourceLayer;
      if (record.type === 'INSERT') {
        const blockName = name(record, 2).toUpperCase(), block = index.blocks.get(blockName);
        if (!block) fail('CAD_BLOCK_MISSING', `INSERT 引用不存在的 BLOCK：${name(record, 2)}。`);
        if (block.external) continue;
        if (stack.includes(blockName)) fail('CAD_BLOCK_CYCLE', 'CAD BLOCK 包含循环引用。');
        if (stack.length >= cadDxfLimits.maxBlockDepth) fail('CAD_BLOCK_DEPTH_LIMIT', 'CAD BLOCK 嵌套超过 8 层。');
        if (Math.abs(num(record, 210)) > 1e-9 || Math.abs(num(record, 220)) > 1e-9 || Math.abs(num(record, 230, 1) - 1) > 1e-9) {
          warning(warnings, '非默认挤出方向的 INSERT 未展开；请先转为 XY 平面。'); continue;
        }
        const nested = compose(matrix, insertion(record, block));
        if (options.bounds) {
          const local = blockExtent(block, stack);
          if (!local) continue;
          const world = [Infinity, Infinity, -Infinity, -Infinity]; unionBounds(world, corners(local).map(point => transform(nested, point)));
          if (!intersects(world, options.bounds)) continue;
        }
        walk(block.start, block.end, nested, layer, [...stack, blockName]);
      } else if ((!selected || selected.has(layer)) && supported.has(record.type)) {
        const shape = localGeometry(record, warnings);
        if (shape) emit(shape, matrix, layer);
      }
    }
  };
  walk(index.entities.start, index.entities.end, [index.scale, 0, 0, index.scale, 0, 0], undefined, []);
  if (!segments.length && !polygons.length) fail('CAD_NO_GEOMETRY', '选定图层和范围没有可解析的平面线段或闭合图形。');
  warning(warnings, 'CAD 仅作为二维几何底图；文字不是设备绑定，原图未确定实时状态、房间语义或真实高度。');
  const plan = {schemaVersion: 1, units: index.units, layers: [...emittedLayers].map(([name, count]) => ({name, count})),
    segments, polygons, texts, bounds, warnings: [...warnings]};
  const errors = validateCadPlan(plan);
  if (errors.length) throw new CadDxfError('CAD_PLAN_INVALID', 'CAD 平面结果未通过校验。', errors);
  return plan;
}

/** Validate worker/imported data again before showing it or generating a scene. */
export function validateCadPlan(plan) {
  const errors = [], error = message => { if (errors.length < 40) errors.push(message); };
  const object = value => value && typeof value === 'object' && !Array.isArray(value);
  if (!object(plan)) return ['CAD 平面必须是对象。'];
  const fields = ['schemaVersion', 'units', 'layers', 'segments', 'polygons', 'texts', 'bounds', 'warnings'];
  if (Object.keys(plan).some(key => !fields.includes(key)) || fields.some(key => !Object.hasOwn(plan, key))) error('CAD 平面字段不完整或包含未知字段。');
  if (plan.schemaVersion !== 1 || !['relative', 'm', 'mm'].includes(plan.units)) error('CAD 平面版本或单位不合法。');
  if (!validBounds(plan.bounds)) error('CAD 平面范围不合法。');
  const layerNames = new Set(); let totalPoints = 0;
  if (!Array.isArray(plan.layers) || plan.layers.length > cadDxfLimits.maxLayers) error('CAD 图层数组超过上限。');
  else for (const layer of plan.layers) {
    if (!object(layer) || Object.keys(layer).some(key => !['name', 'count'].includes(key)) || !validLayer(layer.name)
      || !Number.isInteger(layer.count) || layer.count < 0 || layer.count > cadDxfLimits.maxExpandedEntities || layerNames.has(layer.name)) error('CAD 图层名称、计数或唯一性不合法。');
    else layerNames.add(layer.name);
  }
  const pointsInPlan = points => {
    totalPoints += points.length;
    if (!points.every(validPoint)) { error('CAD 几何需要有界二维坐标。'); return; }
    if (validBounds(plan.bounds) && points.some(point => !pointInside(point, plan.bounds))) error('CAD 几何超出平面范围。');
  };
  if (!Array.isArray(plan.segments) || plan.segments.length > cadDxfLimits.maxSegments) error('CAD 线段数组超过 8000 项。');
  else for (const segment of plan.segments) {
    if (!object(segment) || Object.keys(segment).some(key => !['a', 'b', 'layer'].includes(key)) || !layerNames.has(segment.layer)) error('CAD 线段字段或图层不合法。');
    else pointsInPlan([segment.a, segment.b]);
  }
  if (!Array.isArray(plan.polygons) || plan.polygons.length > cadDxfLimits.maxPolygons) error('CAD 闭合图形数组超过 1000 项。');
  else for (const polygon of plan.polygons) {
    if (!object(polygon) || Object.keys(polygon).some(key => !['points', 'layer'].includes(key)) || !layerNames.has(polygon.layer)
      || !Array.isArray(polygon.points) || polygon.points.length < 3 || polygon.points.length > cadDxfLimits.maxPolygonPoints) error('CAD 闭合图形字段、图层或顶点数量不合法。');
    else pointsInPlan(polygon.points);
  }
  if (!Array.isArray(plan.texts) || plan.texts.length > cadDxfLimits.maxTexts) error('CAD 文字数组超过 2000 项。');
  else for (const text of plan.texts) {
    if (!object(text) || Object.keys(text).some(key => !['text', 'x', 'y', 'layer'].includes(key)) || !layerNames.has(text.layer)
      || typeof text.text !== 'string' || !text.text.length || text.text.length > cadDxfLimits.maxTextLength) error('CAD 文字字段、图层或长度不合法。');
    else pointsInPlan([[text.x, text.y]]);
  }
  if (!Array.isArray(plan.warnings) || plan.warnings.length > cadDxfLimits.maxWarnings
    || plan.warnings.some(value => typeof value !== 'string' || value.length > 4096)) error('CAD 提示数组不合法。');
  if (Array.isArray(plan.segments) && Array.isArray(plan.polygons) && !plan.segments.length && !plan.polygons.length) error('CAD 平面没有几何。');
  if (totalPoints > cadDxfLimits.maxOutputPoints) error('CAD 平面合计超过 100000 顶点。');
  return errors;
}
