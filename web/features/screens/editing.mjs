import {remapDisplaySources} from './scene-composition.mjs';
import {validateScene} from './model.mjs';
import {selectedElementIds, selectionBounds} from './geometry.mjs';
import {getSymbolCapabilities} from './symbol-capabilities.mjs';
import {remapWireAnchors, syncWireAnchors} from './wire-anchors.mjs';

const clone = value => structuredClone(value);
const finite = value => typeof value === 'number' && Number.isFinite(value);
const plain = value => value !== null && typeof value === 'object' && !Array.isArray(value)
  && [Object.prototype, null].includes(Object.getPrototypeOf(value));
const maxBytes = 2097152;
const snippetType = 'powercomm-screen-selection';
let idCounter = 0;

export class ScreenEditError extends Error {
  constructor(code, message, details = []) {
    super(message);
    this.name = 'ScreenEditError';
    this.code = code;
    this.details = details;
  }
}

function validScene(scene) {
  const errors = validateScene(scene);
  if (errors.length) throw new ScreenEditError('SCENE_INVALID', `本次操作未应用：${errors.slice(0, 3).join('；')}`, errors);
  return scene;
}

function selection(scene, ids, {expandGroups = true} = {}) {
  if (!Array.isArray(ids) || ids.length > 2000 || ids.some(id => typeof id !== 'string'))
    throw new ScreenEditError('SELECTION_INVALID', '选择需要有界的图元 ID 列表。');
  const available = new Set(scene.elements.map(element => element.id));
  if (ids.some(id => !available.has(id))) throw new ScreenEditError('SELECTION_INVALID', '选择的图元已不存在，请重新选择。');
  const selected = new Set(expandGroups ? selectedElementIds(scene, ids) : ids);
  return scene.elements.filter(element => selected.has(element.id));
}

const unitKey = element => element.groupId ? `group:${element.groupId}` : `element:${element.id}`;

function unitsOf(scene, selected) {
  const units = new Map();
  for (const element of selected) {
    const key = unitKey(element);
    if (!units.has(key)) units.set(key, {key, elements: []});
    units.get(key).elements.push(element);
  }
  for (const unit of units.values()) unit.box = selectionBounds(scene, unit.elements.map(element => element.id));
  return [...units.values()];
}

/** Atomic layout changes. A group is one unit and the reference unit never moves. */
export function arrangeElements(scene, ids, mode, referenceId = ids?.[0]) {
  validScene(scene);
  if (!['left', 'right', 'top', 'bottom', 'center', 'middle', 'width', 'height', 'size', 'distributeX', 'distributeY'].includes(mode))
    throw new ScreenEditError('ARRANGE_MODE_INVALID', '未知排列方式。');
  const selected = selection(scene, ids);
  if (!selected.length) return scene;
  const reference = selected.find(element => element.id === referenceId);
  if (!reference) throw new ScreenEditError('REFERENCE_INVALID', '基准图元必须属于当前选区。');
  const units = unitsOf(scene, selected);
  if (units.length < 2) return scene;
  const referenceUnit = units.find(unit => unit.key === unitKey(reference));
  const changes = new Map();

  if (mode === 'distributeX' || mode === 'distributeY') {
    if (units.length < 3) return scene;
    const horizontal = mode === 'distributeX';
    const start = horizontal ? 'left' : 'top', end = horizontal ? 'right' : 'bottom';
    const size = horizontal ? 'width' : 'height';
    const sorted = units.map((unit, index) => ({...unit, index}))
      .sort((a, b) => a.box[start] - b.box[start] || a.index - b.index);
    const gap = (sorted.at(-1).box[end] - sorted[0].box[start] - sorted.reduce((sum, unit) => sum + unit.box[size], 0))
      / (sorted.length - 1);
    let position = sorted[0].box[end] + gap;
    // Both outside units stay exactly where they were, including their other axis.
    for (const unit of sorted.slice(1, -1)) {
      const shift = position - unit.box[start];
      for (const element of unit.elements) changes.set(element.id, {...element,
        x: element.x + (horizontal ? shift : 0), y: element.y + (horizontal ? 0 : shift)});
      position += unit.box[size] + gap;
    }
  } else {
    const resize = ['width', 'height', 'size'].includes(mode);
    for (const unit of units) {
      if (unit === referenceUnit) continue;
      if (resize) {
        const changeWidth = mode !== 'height', changeHeight = mode !== 'width';
        if ((changeWidth && (unit.box.width <= 0 || referenceUnit.box.width <= 0))
          || (changeHeight && (unit.box.height <= 0 || referenceUnit.box.height <= 0)))
          throw new ScreenEditError('DEGENERATE_GEOMETRY', '零跨度连线无法按该方向统一尺寸。');
        let sx = changeWidth ? referenceUnit.box.width / unit.box.width : 1;
        let sy = changeHeight ? referenceUnit.box.height / unit.box.height : 1;
        // A unit containing fixed artwork scales as a whole so its layout and
        // every member's ratio survive equal-width / equal-height operations.
        if (unit.elements.some(element => getSymbolCapabilities(element).aspectLocked)) {
          if (mode === 'size' && Math.abs(sx - sy) > Math.max(1, Math.abs(sx), Math.abs(sy)) * 1e-10)
            throw new ScreenEditError('ASPECT_RATIO_MISMATCH', '固定外观图元或所在组的宽高比与基准不一致，无法等尺寸；请使用等宽或等高。本次操作未应用。');
          const scale = mode === 'height' ? sy : sx;
          sx = scale; sy = scale;
        }
        if ((sx !== 1 || sy !== 1) && unit.elements.some(element => element.rotation % 360 !== 0))
          throw new ScreenEditError('ROTATED_RESIZE_UNSUPPORTED', '选区含旋转图元，请将旋转角恢复为 0° 后统一尺寸；本次操作未应用。');
        for (const element of unit.elements) {
          if (sx === 1 && sy === 1) continue;
          const changed = {...element, x: unit.box.left + (element.x - unit.box.left) * sx,
            y: unit.box.top + (element.y - unit.box.top) * sy,
            width: element.width * sx, height: element.height * sy};
          if (element.kind === 'polygon') changed.points = element.points.map(point => ({
            x: Math.max(0, Math.min(changed.width, point.x === element.width ? changed.width : point.x / element.width * changed.width)),
            y: Math.max(0, Math.min(changed.height, point.y === element.height ? changed.height : point.y / element.height * changed.height)),
          }));
          if (element.kind === 'wire') {
            changed.points = element.points.map(point => ({x: point.x * sx, y: point.y * sy}));
            changed.width = Math.max(1, Math.max(...changed.points.map(point => point.x)) - Math.min(...changed.points.map(point => point.x)));
            changed.height = Math.max(1, Math.max(...changed.points.map(point => point.y)) - Math.min(...changed.points.map(point => point.y)));
          }
          changes.set(element.id, changed);
        }
      } else {
        let dx = 0, dy = 0;
        if (mode === 'left') dx = referenceUnit.box.left - unit.box.left;
        if (mode === 'right') dx = referenceUnit.box.right - unit.box.right;
        if (mode === 'top') dy = referenceUnit.box.top - unit.box.top;
        if (mode === 'bottom') dy = referenceUnit.box.bottom - unit.box.bottom;
        if (mode === 'center') dx = (referenceUnit.box.left + referenceUnit.box.right - unit.box.left - unit.box.right) / 2;
        if (mode === 'middle') dy = (referenceUnit.box.top + referenceUnit.box.bottom - unit.box.top - unit.box.bottom) / 2;
        for (const element of unit.elements) changes.set(element.id, {...element, x: element.x + dx, y: element.y + dy});
      }
    }
  }
  if (!changes.size) return scene;
  return validScene(syncWireAnchors({...scene, elements: scene.elements.map(element => changes.get(element.id) ?? element)}));
}

function snippetScene(snippet) {
  return {schemaVersion: 1, projectId: 'selection', screenId: 'selection', name: '选区',
    width: 100, height: 100, background: '#ffffff', gridSize: 20,
    elements: snippet.elements, resources: snippet.resources};
}

/** Local clipboard/template input only. It cannot carry a point binding or scene metadata. */
export function normalizeSelectionSnippet(input) {
  let value = input;
  if (typeof value === 'string') {
    if (new TextEncoder().encode(value).length > maxBytes)
      throw new ScreenEditError('SNIPPET_TOO_LARGE', '剪贴板内容超过 2 MiB。');
    try { value = JSON.parse(value); } catch { throw new ScreenEditError('SNIPPET_INVALID', '剪贴板内容不是有效的图形 JSON。'); }
  }
  if (!plain(value) || Object.keys(value).length !== 4
    || !['schemaVersion', 'type', 'elements', 'resources'].every(key => Object.hasOwn(value, key))
    || value.schemaVersion !== 1 || value.type !== snippetType
    || !Array.isArray(value.elements) || !value.elements.length || value.elements.length > 2000
    || !Array.isArray(value.resources) || value.resources.length > 16)
    throw new ScreenEditError('SNIPPET_INVALID', '剪贴板需要版本 1 的有界图形选区。');
  if (value.elements.some(element => !plain(element) || Object.hasOwn(element, 'primaryRef') || Object.hasOwn(element, 'modelRef') || Object.hasOwn(element, 'binding') || Object.hasOwn(element, 'statusBindings') || Object.hasOwn(element, 'linkScreenId')))
    throw new ScreenEditError('SNIPPET_BINDING_FORBIDDEN', '图形剪贴板不能携带真实点位绑定或画面跳转。');
  let bytes;
  try { bytes = new TextEncoder().encode(JSON.stringify(value)).length; }
  catch { throw new ScreenEditError('SNIPPET_INVALID', '剪贴板内容无法序列化。'); }
  if (bytes > maxBytes) throw new ScreenEditError('SNIPPET_TOO_LARGE', '剪贴板内容超过 2 MiB。');
  validScene(snippetScene(value));
  const referenced = new Set(value.elements.filter(element => element.kind === 'image').map(element => element.resourceId));
  if (value.resources.some(resource => !referenced.has(resource.id)))
    throw new ScreenEditError('SNIPPET_RESOURCE_CLOSURE', '剪贴板只能包含选区实际使用的图片资源。');
  return clone(value);
}

/** Copy a whole selected group, retaining layout slots while removing live project references. */
export function serializeSelection(scene, ids, options) {
  validScene(scene);
  const selected = selection(scene, ids, options);
  const idMap = new Map(selected.map(element => [element.id, element.id]));
  const elements = selected.map(element => {
    const copied = clone(element);
    if (element.electrical?.role === 'port') throw new ScreenEditError('PORT_COPY','请先解除跨图接线，再复制或剪切端口。');
    if (element.panel?.type === 'embed')
      throw new ScreenEditError('SNIPPET_EMBED', '子画面引用不能带到其他画面。请用复制副本，或在目标画面重新选择嵌入对象。');
    delete copied.binding;
    delete copied.statusBindings;
    delete copied.linkScreenId;
    delete copied.drawingLayerId;
    delete copied.componentRef;
    delete copied.modelRef;
    delete copied.primaryRef;
    delete copied.equipmentId;
    delete copied.placementStatus;
    return remapDisplaySources(remapWireAnchors(copied, idMap),idMap,false);
  });
  if (!elements.length) throw new ScreenEditError('SELECTION_EMPTY', '请先选择需要复制的图元。');
  const resourceIds = new Set(elements.filter(element => element.kind === 'image').map(element => element.resourceId));
  return normalizeSelectionSnippet({schemaVersion: 1, type: snippetType, elements,
    resources: scene.resources.filter(resource => resourceIds.has(resource.id)).map(clone)});
}

function freshId(prefix, occupied) {
  for (let attempt = 0; attempt < 16; attempt++) {
    const candidate = `${prefix}-${globalThis.crypto?.randomUUID?.() ?? Date.now().toString(36)}-${(++idCounter).toString(36)}`;
    if (!occupied.has(candidate)) { occupied.add(candidate); return candidate; }
  }
  throw new ScreenEditError('ID_ALLOCATION_FAILED', '无法分配新的图元标识，请重试。');
}

/** Paste at the world-space top-left of the snippet's actual bounds; never overwrite an existing resource. */
export function pasteSelection(scene, input, x, y) {
  validScene(scene);
  const snippet = normalizeSelectionSnippet(input);
  if (!finite(x) || !finite(y)) throw new ScreenEditError('PASTE_POSITION_INVALID', '粘贴位置需要有限坐标。');
  if (scene.elements.length + snippet.elements.length > 2000 || scene.resources.length + snippet.resources.length > 16)
    throw new ScreenEditError('PASTE_CAPACITY_EXCEEDED', '粘贴后将超过 2000 个图元或 16 个图片资源，本次操作未应用。');
  const selectedScene = snippetScene(snippet);
  const box = selectionBounds(selectedScene, snippet.elements.map(element => element.id));
  const dx = x - box.left, dy = y - box.top;
  const elementIds = new Set([...scene.elements, ...snippet.elements].map(element => element.id));
  const groupIds = new Set([...scene.elements, ...snippet.elements].map(element => element.groupId).filter(Boolean));
  const resourceIds = new Set([...scene.resources, ...snippet.resources].map(resource => resource.id));
  const groupMap = new Map(), resourceMap = new Map();
  const resources = snippet.resources.map(resource => {
    const id = freshId('image', resourceIds);
    resourceMap.set(resource.id, id);
    return {...resource, id};
  });
  const idMap = new Map(snippet.elements.map(element => [element.id, freshId('element', elementIds)]));
  const inserted = [...snippet.elements].sort((a, b) => a.layer - b.layer).map(element => {
    const copied = {...element, id: idMap.get(element.id), x: element.x + dx, y: element.y + dy};
    if (element.groupId) {
      if (!groupMap.has(element.groupId)) groupMap.set(element.groupId, freshId('group', groupIds));
      copied.groupId = groupMap.get(element.groupId);
    }
    if (element.kind === 'image') copied.resourceId = resourceMap.get(element.resourceId);
    return remapDisplaySources(remapWireAnchors(copied, idMap),idMap,false);
  });
  // Layered drawings can contain locked or temporarily isolated objects. Keep their
  // z-indices untouched. Equal indices at the upper bound use stable scene order.
  const top = Math.max(-1, ...scene.elements.map(e => e.layer)) + 1;
  const elements = scene.drawingLayers
    ? [...scene.elements, ...inserted.map((e, i) => ({...e, layer: Math.min(10000, top + i)}))]
    : [...[...scene.elements].sort((a, b) => a.layer - b.layer), ...inserted]
        .map((element, layer) => ({...element, layer}));
  const result = validScene({...scene, elements, resources: [...scene.resources, ...resources]});
  return {scene: result, ids: inserted.map(element => element.id), idMap};
}
