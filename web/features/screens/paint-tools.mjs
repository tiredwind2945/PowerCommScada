import {kinds, validateScene} from './model.mjs';
import {ScreenEditError} from './editing.mjs';
import {canEditElementProperty} from './symbol-capabilities.mjs';
import {surfaceGradient} from './surface-fill.mjs';
import {editorLayers} from './drawing-layers.mjs';

const styleKeys = ['stroke', 'fill', 'strokeWidth', 'fillGradient'];
const color = value => typeof value === 'string' && (value === 'none' || /^#[0-9a-f]{6}$/i.test(value));

function checked(scene) {
  const errors = validateScene(scene);
  if (errors.length) throw new ScreenEditError('SCENE_INVALID', `未应用修改，${errors[0]}`, errors);
  return scene;
}

function requireAppearance(element) {
  if (!kinds.some(item => item.kind === element?.kind))
    throw new ScreenEditError('STYLE_UNKNOWN', '请选择有效的图元。');
  if (!canEditElementProperty(element, 'stroke') || !canEditElementProperty(element, 'strokeWidth'))
    throw new ScreenEditError('STYLE_FIXED', '固定外观图元不能使用格式刷。');
  const {stroke, fill, strokeWidth} = element;
  if (!color(stroke) || !color(fill) || !Number.isFinite(strokeWidth) || strokeWidth < 0 || strokeWidth > 20)
    throw new ScreenEditError('STYLE_INVALID', '图元颜色或线宽无效。');
  if (Object.hasOwn(element, 'fillGradient')) {
    if (!canEditElementProperty(element, 'fillGradient') || !surfaceGradient(element))
      throw new ScreenEditError('STYLE_GRADIENT', '渐变仅适用于未绑定点位且有填充色的矩形、圆角矩形、多边形和椭圆。');
  }
}

export function captureStyle(element) {
  requireAppearance(element);
  const {stroke, fill, strokeWidth} = element;
  const style = {stroke, fill, strokeWidth};
  if (element.fillGradient) style.fillGradient = {...element.fillGradient};
  return style;
}

/** The editor supplies exact target IDs, including any intended group members. */
export function applyStyle(scene, ids, style) {
  if (!style || typeof style !== 'object' || Array.isArray(style)
      || !styleKeys.slice(0, 3).every(key => Object.hasOwn(style, key))
      || Object.keys(style).some(key => !styleKeys.includes(key)))
    throw new ScreenEditError('STYLE_INVALID', '格式刷内容无效，请重新取样。');
  if (!Array.isArray(ids) || !ids.length || ids.length > scene.elements.length)
    throw new ScreenEditError('SELECTION_INVALID', '请选择要应用格式的图元。');
  const remaining = new Set(ids);
  const {protectedIds} = editorLayers(scene);
  const elements = scene.elements.map(element => {
    if (!remaining.delete(element.id)) return element;
    if (protectedIds.has(element.id))
      throw new ScreenEditError('STYLE_LOCKED', '目标包含锁定或隐藏的图元，请先显示并解锁相关图层。');
    const next = {...element, stroke: style.stroke, fill: style.fill, strokeWidth: style.strokeWidth};
    if (Object.hasOwn(style, 'fillGradient')) next.fillGradient = {...style.fillGradient};
    else delete next.fillGradient;
    requireAppearance(next);
    return next;
  });
  if (remaining.size) throw new ScreenEditError('SELECTION_INVALID', '目标图元已不存在，请重新选择。');
  return checked({...scene, elements});
}

export const textLimit = 512;

/** null means the whole scene. An empty selection or edit allowlist never widens the scope. */
export function previewTextReplacements(scene, {find, replace, ids = null, editableIds}) {
  if (typeof find !== 'string' || typeof replace !== 'string' || find.length > textLimit || replace.length > textLimit)
    throw new ScreenEditError('TEXT_TOO_LONG', '查找和替换文字各限 512 个字符。');
  const preview = {rows: [], skipped: 0, occurrences: 0};
  if (!find) return preview;
  const selection = ids === null ? null : new Set(ids);
  const editable = new Set(editableIds);
  const {protectedIds} = editorLayers(scene);
  const deviceGroups = new Set(scene.collector?.devices.map(device => device.groupId));
  for (const e of scene.elements) {
    if (e.kind !== 'text' || (selection && !selection.has(e.id)) || !e.text.includes(find)) continue;
    if (!editable.has(e.id) || protectedIds.has(e.id) || e.binding || e.bindingSlot || e.statusBindings || e.equipmentId
        || e.linkScreenId || deviceGroups.has(e.groupId)) {
      preview.skipped++;
      continue;
    }
    // Literal matching, including $&, backslashes and punctuation. Check the
    // expanded length before joining so an overlong preview stays bounded.
    const parts = e.text.split(find);
    const count = parts.length - 1;
    const length = e.text.length + count * (replace.length - find.length);
    const after = length > textLimit ? null : parts.join(replace);
    preview.rows.push({id:e.id, x:e.x, y:e.y, before:e.text, after, count});
    preview.occurrences += count;
  }
  return preview;
}

export function applyTextReplacements(scene, options, chosenIds) {
  if (!options.find || options.find === options.replace || !Array.isArray(chosenIds) || !chosenIds.length)
    throw new ScreenEditError('TEXT_UNCHANGED', '请查找文字，填写不同的替换内容并勾选要修改的文字。');
  const selected = new Set(chosenIds);
  // Recompute from the current scene and editable scope, never trust preview text.
  const changes = new Map();
  for (const {id, after} of previewTextReplacements(scene, options).rows) {
    if (!selected.has(id)) continue;
    if (after === null) throw new ScreenEditError('TEXT_TOO_LONG', '部分替换结果超过 512 个字符，整批未应用。');
    changes.set(id, after);
  }
  if (changes.size !== selected.size)
    throw new ScreenEditError('SELECTION_INVALID', '部分文字已更改或不可编辑，请重新查找。');
  const elements = scene.elements.map(e => changes.has(e.id) ? {...e, text: changes.get(e.id)} : e);
  return {scene:checked({...scene, elements}), ids:[...changes.keys()]};
}
