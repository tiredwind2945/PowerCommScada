import {validateScene} from './model.mjs';
import {resizeGeometry, elementBounds} from './geometry.mjs';
import {syncWireAnchors} from './wire-anchors.mjs';
import {ScreenEditError} from './editing.mjs';
import {canEditElementProperty, getSymbolCapabilities} from './symbol-capabilities.mjs';

const editableProperties = new Set(['text', 'stroke', 'fill', 'fillGradient', 'strokeWidth', 'rotation',
  'x', 'y', 'width', 'height', 'layer', 'binding', 'linkScreenId']);
const valid = scene => {
  const errors = validateScene(scene);
  if (errors.length) throw new ScreenEditError('SCENE_INVALID', `本次操作未应用：${errors.slice(0, 3).join('；')}`, errors);
  return scene;
};

/** Atomic inspector edits: protected members cannot be recoloured through multi-selection. */
export function updateElementProperty(scene, ids, key, value) {
  valid(scene);
  if (!editableProperties.has(key)) throw new ScreenEditError('PROPERTY_INVALID', '该属性不能通过通用图元编辑修改。');
  const available = new Set(scene.elements.map(element => element.id));
  if (!Array.isArray(ids) || ids.length > 2000 || ids.some(id => typeof id !== 'string' || !available.has(id)))
    throw new ScreenEditError('SELECTION_INVALID', '选择的图元已不存在，请重新选择。');
  // The editor expands normal group selection itself. Alt selects a single member.
  const selected = new Set(ids);
  const elements = scene.elements.filter(element => selected.has(element.id));
  if (!elements.length) return scene;
  if (key === 'rotation' && value !== 0 && elements.some(element => element.startAnchor || element.endAnchor))
    throw new ScreenEditError('WIRE_ROTATION_LOCKED', '已接线的导线不能旋转。请旋转设备或先解除端点连接。');
  if (elements.some(element => !canEditElementProperty(element, key, value)))
    throw new ScreenEditError('PROPERTY_LOCKED', '选区包含固定外观图元，不能修改配色、线宽或旋转；本次操作未应用。');
  if (key === 'width' || key === 'height') {
    if (!Number.isFinite(value) || value < 1 || value > 10000)
      throw new ScreenEditError('PROPERTY_INVALID', '图元尺寸须在 1～10000 之间。');
    if (elements.some(element => element.rotation % 360 !== 0))
      throw new ScreenEditError('ROTATED_RESIZE_UNSUPPORTED', '将旋转角恢复为 0° 后调整尺寸；本次操作未应用。');
    let next = scene;
    for (const element of elements) {
      const box = elementBounds(element);
      next = resizeGeometry(next, element.id, key === 'width' ? 'e' : 's',
        key === 'width' ? value - Math.max(1, box.width) : 0,
        key === 'height' ? value - Math.max(1, box.height) : 0, false);
      // Numeric size edits keep the configured origin. Drag handles retain their
      // opposite-side anchors in geometry.mjs instead.
      if (getSymbolCapabilities(element).aspectLocked) next = {...next,
        elements: next.elements.map(item => item.id === element.id ? {...item, x: element.x, y: element.y} : item)};
    }
    return valid(syncWireAnchors(next));
  }
  const next = {...scene, elements: scene.elements.map(element => {
    if (!selected.has(element.id)) return element;
    const changed = {...element};
    if (key === 'fillGradient' && value === undefined) delete changed.fillGradient;
    else changed[key] = structuredClone(value);
    // Picking a normal colour or transparent fill explicitly restores a solid fill.
    if (key === 'fill') delete changed.fillGradient;
    return changed;
  })};
  return valid(['x', 'y', 'rotation'].includes(key) ? syncWireAnchors(next) : next);
}
