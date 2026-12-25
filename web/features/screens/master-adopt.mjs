import {semanticEqual} from './common-selection-value.mjs';
import {editorLayers} from './drawing-layers.mjs';
import {validateScene} from './model.mjs';
import {remapWireAnchors} from './wire-anchors.mjs';

const near = (a, b) => Math.abs(a - b) <= 1e-6;
const left = items => Math.min(...items.map(e => e.x));
const top = items => Math.min(...items.map(e => e.y));
const withoutCode = label => label.trim().replace(/^\d{1,12}(?=$|\s|[·#号]|Q[FS])\s*/u, '');
const formatMatches = (a, b) => ['property', 'unit', 'decimals'].every(k => a[k] === b[k]);

function sameShape(e, base, dx, dy) {
  return e.kind === base.kind && near(e.x, base.x + dx) && near(e.y, base.y + dy)
    && ['width', 'height', 'rotation'].every(k => near(e[k], base[k]))
    && (!e.points || (e.points.length === base.points.length
      && e.points.every((p, i) => near(p.x, base.points[i].x) && near(p.y, base.points[i].y))));
}

// Legacy groups can have a direct point with no slot. Its display type must still
// agree with the captured slot. Never infer a mapping by the order of the points.
function compatibleSlot(e, member) {
  const source = e.bindingSlot, target = member.bindingSlot;
  if (!target) return !source && !e.binding;
  if (e.binding && !formatMatches(e.binding, target)) return false;
  return source ? source.key === target.key && formatMatches(source, target)
    && withoutCode(source.label) === withoutCode(target.label) : !!e.binding;
}

function matchGroup(items, scene, template) {
  const baseline = template.elements;
  if (items.length !== baseline.length) return {error: `图元数量与母版的 ${baseline.length} 个不一致`};
  const dx = left(items) - left(baseline), dy = top(items) - top(baseline);
  const ids = new Map(), used = new Set(), slots = new Map();
  for (const e of items) {
    const matches = baseline.filter(m => sameShape(e, m, dx, dy));
    if (!matches.length) return {error: '图元类型、相对位置、尺寸或形状不同'};
    if (matches.length !== 1 || used.has(matches[0].id)) return {error: '同一位置有多个候选，无法唯一匹配'};
    const member = matches[0];
    if (!compatibleSlot(e, member)) return {error: '绑定槽、点位类型、单位或精度不一致'};
    if (member.bindingSlot) {
      const key = member.bindingSlot.key, prior = slots.get(key);
      if (prior && (!semanticEqual(prior.bindingSlot, e.bindingSlot) || !semanticEqual(prior.binding, e.binding)))
        return {error: '同一槽位的绑定或显示设置不一致'};
      slots.set(key, e);
    }
    if (!['range', 'zones', 'flow', 'arc'].every(k => semanticEqual(e[k], member[k])))
      return {error: '量程、警戒区、流向或圆弧设置不同'};
    if (e.kind === 'image') {
      const a = scene.resources.find(r => r.id === e.resourceId);
      const b = template.resources.find(r => r.id === member.resourceId);
      if (!a || !b || a.mediaType !== b.mediaType || a.dataBase64 !== b.dataBase64)
        return {error: '图片内容不同'};
    }
    ids.set(e.id, member.id);
    used.add(member.id);
  }
  // Only anchors inside this group have a counterpart in a portable snapshot.
  // External taps stay on their original buses, including each station's ratio.
  const byId = new Map(baseline.map(m => [m.id, m]));
  for (const e of items) if (e.kind === 'wire') {
    const wire = remapWireAnchors(e, ids), member = byId.get(ids.get(e.id));
    if (!['startAnchor', 'endAnchor'].every(k => semanticEqual(wire[k], member[k])))
      return {error: '组内接线目标或端子不同'};
  }
  return {error: '', members: [...ids].map(([elementId, memberId]) => ({elementId, memberId}))};
}

/** Read-only matching. Local labels, colors, element IDs and z-order are never identity keys. */
export function previewAdoption(scene, template, {editableIds} = {}) {
  if (!template?.master || !scene.componentTemplates?.some(t => t.id === template.id && semanticEqual(t, template)))
    throw new Error('当前画面缺少对应的母版快照。');
  if (scene.collector) return [];
  const {protectedIds} = editorLayers(scene), editable = editableIds && new Set(editableIds);
  const groups = new Map(), rows = [];
  for (const e of scene.elements) if (e.groupId && e.groupId !== scene.navigation?.groupId) {
    if (!groups.has(e.groupId)) groups.set(e.groupId, []);
    groups.get(e.groupId).push(e);
  }
  for (const [groupId, items] of groups) {
    if (items.some(e => e.componentRef || e.modelRef || e.primaryRef || e.panel || e.electrical)) continue;
    const name = items.find(e => e.kind === 'text' && !e.binding && !e.bindingSlot && e.text.trim())?.text.trim() || groupId;
    const blocked = items.some(e => protectedIds.has(e.id) || (editable && !editable.has(e.id)));
    const match = blocked ? {error: '组内图元位于锁定、隐藏或未独显的图层'} : matchGroup(items, scene, template);
    rows.push({groupId, name, count: items.length, boundCount: items.filter(e => e.binding).length,
      top: top(items), left: left(items), projectId: scene.projectId, screenId: scene.screenId, templateId: template.id, ...match});
  }
  return rows.sort((a, b) => a.top - b.top || a.left - b.left);
}

/** Recompute each selected mapping before making one immutable scene edit. */
export function applyAdoption(scene, template, rows) {
  if (!Array.isArray(rows) || !rows.length || rows.length > 2000) throw new Error('请选择要关联的设备组。');
  const candidates = new Map(previewAdoption(scene, template).map(row => [row.groupId, row]));
  const refs = new Map();
  for (const row of rows) {
    const current = candidates.get(row?.groupId);
    if (!current || current.error || row.error || !semanticEqual(current, row))
      throw new Error(current?.error || row?.error || '选中的设备组或母版已变化，请重新预览。');
    candidates.delete(row.groupId);
    for (const {elementId, memberId} of current.members) refs.set(elementId, {templateId: template.id, memberId});
  }
  const result = {...scene, elements: scene.elements.map(e =>
    refs.has(e.id) ? {...e, componentRef: refs.get(e.id)} : e)};
  const errors = validateScene(result);
  if (errors.length) throw new Error(errors[0]);
  return result;
}
