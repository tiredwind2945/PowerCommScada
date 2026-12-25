import {semanticEqual} from './common-selection-value.mjs';

const defaultLayers = Object.freeze([Object.freeze({id: 'base', name: '默认层', hidden: false, locked: false})]);
export const drawingLayers = scene => scene?.drawingLayers ?? defaultLayers;
export const layerOf = e => e.drawingLayerId ?? 'base';
const validName = name => typeof name === 'string' && name.length >= 1 && name.length <= 48 &&
  name === name.trim() && !/[\u0000-\u001f\u007f-\u009f]/.test(name);

export function validateDrawingLayers(scene, error) {
  const ids = new Set(), names = new Set();
  if (Object.hasOwn(scene, 'drawingLayers')) {
    const layers = scene.drawingLayers;
    if (!Array.isArray(layers) || !layers.length || layers.length > 64)
      return error('drawingLayers', '图层数量应为 1～64 层');
    layers.forEach((layer, index) => {
      const path = 'drawingLayers[' + index + ']';
      if (!layer || typeof layer !== 'object' || Array.isArray(layer) || Object.keys(layer).length !== 4
          || typeof layer.locked !== 'boolean' || typeof layer.hidden !== 'boolean')
        return error(path, '图层需要标识、名称、显隐和锁定设置');
      if (typeof layer.id !== 'string' || !/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(layer.id)
        || ids.has(layer.id) || (!index && layer.id !== 'base')) error(path, '首层必须为 base，图层标识须合法且唯一');
      if (!validName(layer.name) || names.has(layer.name)) error(path, '图层名称须为 1～48 个字符且不能重复或含首尾空格');
      ids.add(layer.id);
      names.add(layer.name);
    });
  }
  if (Array.isArray(scene.elements)) scene.elements.slice(0, 2000).forEach((element, index) => {
    if (element && Object.hasOwn(element, 'drawingLayerId') &&
        (element.drawingLayerId === 'base' || !ids.has(element.drawingLayerId)))
      error('elements[' + index + '].drawingLayerId', '指定图层不存在，默认层应省略此字段');
  });
}

// The editor filters the canvas only. Published views and point authorization use the full scene.
export function editorLayers(scene, currentId, soloId) {
  const layers = drawingLayers(scene);
  const byId = new Map(layers.map(layer => [layer.id, layer]));
  const solo = byId.get(soloId);
  const isolated = solo && !solo.hidden ? solo.id : '';
  const visible = layer => !layer.hidden && (!isolated || isolated === layer.id);
  const writable = layers.filter(layer => visible(layer) && !layer.locked);
  const current = writable.find(layer => layer.id === currentId) ?? writable[0];
  const protectedGroups = new Set(), protectedIds = new Set(), hidden = new Set();
  const counts = new Map(layers.map(layer => [layer.id, 0]));
  const elements = scene?.elements ?? [];
  for (const e of elements) {
    const id = layerOf(e), layer = byId.get(id);
    counts.set(id, counts.get(id) + 1);
    if (!visible(layer)) hidden.add(e.id);
    if (layer.locked || hidden.has(e.id)) {
      protectedIds.add(e.id);
      if (e.groupId) protectedGroups.add(e.groupId);
    }
  }
  // Editing a partial group would silently move or delete inaccessible siblings.
  for (const e of elements) if (protectedGroups.has(e.groupId)) protectedIds.add(e.id);
  const available = elements.filter(e => !protectedIds.has(e.id));
  return {layers, byId, current, writable, counts, hidden, protectedIds, isolated,
    editableIds: available.map(e => e.id),
    canvas: hidden.size ? {...scene, elements: elements.filter(e => !hidden.has(e.id))} : scene,
    selectable: protectedIds.size ? {...scene, elements: available} : scene};
}

export function addDrawingLayer(scene, name) {
  const layers = drawingLayers(scene);
  if (layers.length >= 64) throw new Error('最多可建 64 个图层。');
  let i = 1;
  while (layers.some(layer => layer.id === 'layer-' + i)) ++i;
  const id = 'layer-' + i;
  return {...scene, drawingLayers: [...layers, {id, name: checkedName(layers, name), hidden: false, locked: false}]};
}

function checkedName(layers, name, except) {
  const value = name.trim();
  if (!validName(value)) throw new Error('请输入 1～48 个字符的图层名称。');
  if (layers.some(layer => layer.id !== except && layer.name === value)) throw new Error('已有同名图层，请换一个名称。');
  return value;
}

export function changeDrawingLayer(scene, id, changes) {
  const layers = drawingLayers(scene);
  if (!layers.some(layer => layer.id === id)) throw new Error('图层已不存在。');
  return {...scene, drawingLayers: layers.map(layer => layer.id !== id ? layer : {
    ...layer, ...changes, name: checkedName(layers, changes.name ?? layer.name, id)
  })};
}

export function deleteDrawingLayer(scene, id) {
  const layer = drawingLayers(scene).find(item => item.id === id);
  if (id === 'base' || !layer || layer.locked) throw new Error('默认层与锁定层不能删除。');
  if (scene.elements.some(e => layerOf(e) === id)) throw new Error('请先将图元移到其他层，再删除空层。');
  return {...scene, drawingLayers: drawingLayers(scene).filter(item => item.id !== id)};
}

function putOnLayer(e, id) {
  if (layerOf(e) === id) return e;
  const next = {...e};
  if (id === 'base') delete next.drawingLayerId;
  else next.drawingLayerId = id;
  return next;
}

export function assignLayer(scene, ids, target) {
  const layer = drawingLayers(scene).find(item => item.id === target);
  if (!layer || layer.hidden || layer.locked) throw new Error('请先显示并解锁目标图层。');
  const selected = new Set(ids);
  return {...scene, elements: scene.elements.map(e => selected.has(e.id) ? putOnLayer(e, target) : e)};
}

export function placeOnCurrentLayer(before, after, state) {
  if (!state.current) throw new Error('没有可绘制的图层，请显示并解锁一个图层。');
  const previous = new Set(before.elements.map(e => e.id));
  return {...after, elements: after.elements.map(e => previous.has(e.id) ? e : putOnLayer(e, state.current.id))};
}

export function protectedEditError(before, after, state) {
  if (!state.protectedIds.size || before.elements === after.elements) return '';
  const next = new Map(after.elements.map(e => [e.id, e]));
  for (const e of before.elements) {
    if (!state.protectedIds.has(e.id) || semanticEqual(e, next.get(e.id))) continue;
    const name = state.byId.get(layerOf(e)).name;
    return '操作会改动受保护的' + (e.kind === 'wire' ? '连线' : '图元') + '（' + name + '）。请先显示并解锁相关图层。';
  }
  return '';
}
