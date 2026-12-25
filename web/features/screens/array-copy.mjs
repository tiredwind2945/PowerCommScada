import {remapDisplaySources} from './scene-composition.mjs';
import {createElement, kinds, validateScene} from './model.mjs';
import {ScreenEditError} from './editing.mjs';
import {editorLayers} from './drawing-layers.mjs';
import {elementBounds, selectedElementIds} from './geometry.mjs';
import {anchorPosition, remapWireAnchors, reshapeWire, sameWireAnchor} from './wire-anchors.mjs';

const ends = ['startAnchor', 'endAnchor'];
const names = new Map(kinds.map(item => [item.kind, item.label]));
const maximumNumber = 999999999999;
const boundedInteger = (value, min, max) => Number.isInteger(value) && value >= min && value <= max;
const format = (number, digits) => String(number).padStart(digits, '0');
const epsilon = 1e-6;

// Only the leading equipment code changes. Preserve transformer numbers, ratings and the rest of each caption.
function codeOf(text) {
  const match = /^(\s*)(\d{1,12})(?=$|\s|[·#号]|Q[FS])/u.exec(text);
  if (!match || /^\s*(?:[kKmM]?(?:V|A|W|Wh|VA|var)|Hz|℃|%)(?:\s|$|\/)/u.test(text.slice(match[0].length))) return null;
  return {number: Number(match[2]), digits: match[2].length, prefix: match[1], tail: text.slice(match[0].length)};
}

function bounds(elements) {
  const boxes = elements.map(elementBounds);
  const left = Math.min(...boxes.map(box => box.left)), top = Math.min(...boxes.map(box => box.top));
  const right = Math.max(...boxes.map(box => box.right)), bottom = Math.max(...boxes.map(box => box.bottom));
  return {left, top, right, bottom, width: right - left, height: bottom - top};
}

function sourceInfo(scene, ids) {
  if (scene.collector) throw new ScreenEditError('ARRAY_COLLECTOR', '集电线路请通过专用生成器增减设备。');
  const available = new Set(scene.elements.map(e => e.id));
  if (!Array.isArray(ids) || !ids.length || ids.length > 2000 || ids.some(id => !available.has(id)))
    throw new ScreenEditError('ARRAY_SELECTION', '请选择要复制的间隔或图元。');
  const chosen = new Set(selectedElementIds(scene, ids));
  const {protectedIds} = editorLayers(scene);
  if ([...chosen].some(id => protectedIds.has(id)))
    throw new ScreenEditError('ARRAY_PROTECTED', '请先显示并解锁选中间隔的所有图层。');
  const elements = scene.elements.filter(e => chosen.has(e.id)).sort((a, b) => a.layer - b.layer);
  if (elements.some(e => e.electrical?.role === 'port')) throw new ScreenEditError('ARRAY_PORT','跨图端口不能用于间隔复制。');
  if (elements.some(e => e.panel)) throw new ScreenEditError('ARRAY_PANEL', '运行面板请使用复制副本，不能按间隔编号。');
  if (new Set(elements.filter(e => e.componentRef).map(e => e.groupId)).size > 1)
    throw new ScreenEditError('ARRAY_MULTIPLE_INSTANCES', '一次阵列生成一个间隔组，请分别复制不同母版实例。');
  const codes = elements.filter(e => e.kind === 'text').map(e => codeOf(e.text)).filter(Boolean);
  const numbers = [...new Set(codes.map(c => c.number))].sort((a, b) => a - b);
  const external = elements.flatMap(e => ends.map(key => e[key])).filter(a => a && !chosen.has(a.elementId));
  return {elements, box: bounds(elements), numbers, digits: Math.max(1, ...codes.map(c => c.digits)),
    external: external.length, busEnds: external.filter(a => a.busRatio !== undefined).length};
}

export function defaultArrayOptions(scene, ids) {
  let source;
  try {source = sourceInfo(scene, ids);}
  catch (error) {
    if (!(error instanceof ScreenEditError)) throw error;
    return {total: 2, dx: 100, dy: 0, numbering: 'none', start: 1, step: 1, digits: 1, reconnectBus: false};
  }
  const {box, numbers, digits} = source;
  const pitch = size => (Math.ceil(size / scene.gridSize) + 1) * scene.gridSize;
  const x = pitch(box.width), y = pitch(box.height);
  const dx = box.right + x <= scene.width ? x : box.left >= x ? -x : 0;
  const dy = dx ? 0 : box.bottom + y <= scene.height || box.top < y ? y : -y;
  return {total: 2, dx, dy, numbering: numbers.length ? 'replace' : 'none',
    start: (numbers.at(-1) ?? 0) + 1, step: numbers.length ? numbers.at(-1) - numbers[0] + 1 : 1,
    digits, reconnectBus: false};
}

// Flatten one interval into a single group, keeping distinct source groups' slots independent.
function copyTemplates(elements) {
  const slots = new Map(), reserved = new Set(elements.map(e => e.bindingSlot?.key).filter(Boolean));
  let next = 0;
  function newKey() {
    while (reserved.has(`slot-${++next}`)) { /* skip existing keys */ }
    return `slot-${next}`;
  }
  const used = new Set();
  return elements.map(element => {
    const {binding, bindingSlot, ...copy} = element;
    for (const key of ['statusBindings', 'equipmentId', 'placementStatus', 'modelRef', 'primaryRef', 'linkScreenId']) delete copy[key];
    if (bindingSlot || binding) {
      const signature = JSON.stringify([element.groupId, bindingSlot
        ? ['slot', bindingSlot.key, bindingSlot.label, bindingSlot.property, bindingSlot.unit, bindingSlot.decimals]
        : ['binding', binding.nodeId, binding.pointId, binding.property, binding.unit, binding.decimals]]);
      if (!slots.has(signature)) {
        const key = bindingSlot && !used.has(bindingSlot.key) ? bindingSlot.key : newKey();
        used.add(key);
        slots.set(signature, bindingSlot ? {...bindingSlot, key} : {key, label: `${names.get(element.kind)} ${slots.size + 1}`,
          property: binding.property, unit: binding.unit, decimals: binding.decimals});
      }
      copy.bindingSlot = slots.get(signature);
    }
    return copy;
  });
}

function newIds(scene) {
  const occupied = new Set(scene.elements.flatMap(e => [e.id, e.groupId]));
  const prefix = globalThis.crypto?.randomUUID?.() ?? Date.now().toString(36);
  let index = 0;
  return kind => {
    let id;
    do {id = `${kind}-${prefix}-${++index}`;} while (occupied.has(id));
    occupied.add(id);
    return id;
  };
}

function validateOptions(options, info, size) {
  if (!options || typeof options !== 'object') return '复制参数无效。';
  const {total, dx, dy, numbering, start, step, digits, reconnectBus} = options;
  if (!boundedInteger(total, 2, 2000)) return '总数须为 2～2000 的整数，含原件。';
  if (!Number.isFinite(dx) || !Number.isFinite(dy) || Math.abs(dx) > 10000 || Math.abs(dy) > 10000 || (!dx && !dy))
    return '横纵步距须在 −10000～10000 之间，至少一项非零。';
  if (typeof reconnectBus !== 'boolean') return '请确认是否沿原母线接线。';
  if (info.numbers.length ? numbering !== 'replace' : !['none', 'add'].includes(numbering))
    return '有编号的选区须递增编号，无编号的选区可新增编号或不编号。';
  if (numbering !== 'none' && (!boundedInteger(start, 0, maximumNumber)
    || !boundedInteger(step, -maximumNumber, maximumNumber) || !step || !boundedInteger(digits, 1, 12)))
    return '起值须为非负整数，步长须为非零整数，编号和位数最多 12 位。';
  const count = size + (total - 1) * (info.elements.length + (numbering === 'add' ? 1 : 0));
  if (count > 2000) return `复制后有 ${count} 个图元，超过 2000 个上限。`;
  return '';
}

// Project only an explicitly requested existing bus end. Never snap to an unrelated nearby bus.
function reconnect(wire, original, byId, taps, fail) {
  const positions = [];
  for (const [index, key] of ends.entries()) {
    const anchor = original[key];
    if (!anchor || anchor.busRatio === undefined || wire[key]) continue;
    const bus = byId.get(anchor.elementId), angle = bus.rotation * Math.PI / 180;
    const p = wire.points.at(index ? -1 : 0);
    const along = (wire.x + p.x - bus.x - bus.width / 2) * Math.cos(angle)
      + (wire.y + p.y - bus.y - bus.height / 2) * Math.sin(angle) + bus.width / 2;
    if (along < -epsilon || along > bus.width + epsilon) {
      fail('接点超出原母线范围');
      continue;
    }
    const busRatio = Math.max(0, Math.min(1, along / bus.width));
    const occupied = taps.get(bus.id);
    if (occupied.some(r => Math.abs(r - busRatio) * bus.width <= 1e-5)) {
      fail('原母线接点已占用');
      continue;
    }
    occupied.push(busRatio);
    wire[key] = {elementId: bus.id, busRatio};
    positions[index] = anchorPosition(bus, wire[key]);
  }
  if (!positions.length) return wire;
  const result = reshapeWire(wire, positions[0], positions[1]);
  if (!result || sameWireAnchor(wire.startAnchor, wire.endAnchor)) {
    fail('无法在原母线上接线');
    return wire;
  }
  return result;
}

function buildPreview(scene, ids, options) {
  const info = sourceInfo(scene, ids), {box, numbers} = info;
  const error = validateOptions(options, info, scene.elements.length);
  if (error) return {info, rows: [], errors: [error], ids: []};
  const {total, dx, dy, start, step, digits, numbering, reconnectBus} = options;
  const templates = copyTemplates(info.elements), byId = new Map(scene.elements.map(e => [e.id, e]));
  const taken = new Set(), taps = new Map();
  for (const element of scene.elements) {
    const code = element.kind === 'text' && codeOf(element.text);
    if (code) taken.add(code.number);
    if (reconnectBus) for (const key of ends) {
      const anchor = element[key];
      if (anchor?.busRatio === undefined) continue;
      if (!taps.has(anchor.elementId)) taps.set(anchor.elementId, []);
      taps.get(anchor.elementId).push(anchor.busRatio);
    }
  }
  const fresh = newIds(scene), copies = [], rows = [], errors = [];
  const nextLayer = Math.max(0, ...scene.elements.map(e => e.layer)) + 1;
  const sourceNumbers = numbering === 'replace' ? numbers : numbering === 'add' ? [0] : [];
  for (let i = 1; i < total; i++) {
    const issues = new Set(), fail = message => issues.add(message);
    const first = start + step * (i - 1);
    const labels = new Map();
    for (const n of sourceNumbers) {
      const number = first + (n - sourceNumbers[0]);
      if (!boundedInteger(number, 0, maximumNumber)) fail('编号须为不超过 12 位的非负整数');
      else if (taken.has(number)) fail(`编号 ${format(number, digits)} 重复`);
      taken.add(number);
      labels.set(n, format(number, digits));
    }
    const renumber = text => {
      const code = codeOf(text);
      return code && labels.has(code.number) ? code.prefix + labels.get(code.number) + code.tail : text;
    };
    const groupId = fresh('interval'), idMap = new Map(templates.map(e => [e.id, fresh('element')]));
    const batch = templates.map(original => {
      let copy = remapDisplaySources(remapWireAnchors(structuredClone(original), idMap), idMap);
      Object.assign(copy, {id: idMap.get(original.id), groupId, x: original.x + dx * i, y: original.y + dy * i});
      if (numbering === 'replace') {
        if (copy.kind === 'text') copy.text = renumber(copy.text);
        if (copy.bindingSlot) copy.bindingSlot.label = renumber(copy.bindingSlot.label);
      }
      if (reconnectBus && copy.kind === 'wire') copy = reconnect(copy, original, byId, taps, fail);
      return copy;
    });
    if (numbering === 'add') {
      const text = labels.get(0), width = Math.max(40, text.length * 12 + 8);
      const label = {...createElement('text', box.left + (box.width - width) / 2 + dx * i, box.bottom + 4 + dy * i),
        width, height: 24, id: fresh('element'), groupId, text};
      if (templates[0].drawingLayerId) label.drawingLayerId = templates[0].drawingLayerId;
      batch.push(label);
    }
    for (const item of batch) {
      item.layer = Math.min(10000, nextLayer + copies.length);
      copies.push(item);
    }
    const b = bounds(batch);
    if (b.left < -epsilon || b.top < -epsilon || b.right > scene.width + epsilon || b.bottom > scene.height + epsilon)
      fail('超出画布边界');
    const issue = [...issues].join('，');
    if (issue) errors.push(`副本 ${i}：${issue}`);
    rows.push({index: i, box: b, numbers: [...labels.values()], issue});
  }
  const candidate = {...scene, elements: [...scene.elements, ...copies]};
  if (!errors.length) errors.push(...validateScene(candidate));
  return {info, rows, errors, candidate, ids: copies.map(e => e.id),
    overlap: Math.abs(dx) < box.width && Math.abs(dy) < box.height};
}

/** A candidate with validation issues is safe for rendering only. Commits use arrayCopy below. */
export function previewArrayCopy(scene, ids, options = defaultArrayOptions(scene, ids)) {
  try {
    return buildPreview(scene, ids, options);
  } catch (error) {
    if (!(error instanceof ScreenEditError)) throw error;
    return {rows: [], ids: [], errors: [error.message]};
  }
}

export function arrayCopy(scene, ids, options) {
  const result = previewArrayCopy(scene, ids, options);
  if (result.errors.length) throw new ScreenEditError('ARRAY_COPY_INVALID', result.errors[0], result.errors);
  return {scene: result.candidate, ids: result.ids};
}
