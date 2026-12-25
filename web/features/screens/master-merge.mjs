import {checkRemovedSources} from './scene-composition.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {editorLayers} from './drawing-layers.mjs';
import {elementBounds} from './geometry.mjs';
import {anchorPosition, remapWireAnchors, reshapeWire, sameWireAnchor} from './wire-anchors.mjs';

// Never copy project identities, group membership, layer placement or actual bindings from a master.
const localFields = ['displayRules', 'binding', 'statusBindings', 'equipmentId', 'placementStatus', 'linkScreenId'];
const ends = ['startAnchor', 'endAnchor'];
const placement = ['x', 'y', 'width', 'height', 'rotation', 'points'];
const fields = ['kind', ...placement, 'text', 'stroke', 'strokeWidth', 'fill', 'fillGradient', 'bindingSlot',
  'range', 'zones', 'flow', 'arc', 'cornerRadius', ...ends];
const near = (a, b) => Math.abs(a - b) <= 1e-6;
const equal = (a, b) => typeof a === 'number' && typeof b === 'number' ? near(a, b) : semanticEqual(a, b);
const byId = list => new Map(list.map(e => [e.id, e]));
const change = (memberId, field, before, after, kept = false) => ({memberId, field, before, after, kept});
const slotMatches = (a, b) => ['key', 'property', 'unit', 'decimals'].every(key => a?.[key] === b?.[key]);

// Keep the exact displacement of a majority, not the group bounds, which can change
// because of one locally repositioned label or a wire going to an external bus.
function translation(members, baseline) {
  const offsets = members.map(e => {
    const base = baseline.get(e.componentRef.memberId);
    return {x: e.x - base.x, y: e.y - base.y};
  });
  const majority = offsets.find(p => offsets.filter(q => near(p.x, q.x) && near(p.y, q.y)).length > offsets.length / 2);
  return {...(majority ?? offsets[0]), ambiguous: !majority};
}

function atInstance(e, offset, ids) {
  return remapWireAnchors({...e, x: e.x + offset.x, y: e.y + offset.y}, ids);
}

function freshId(prefix, occupied) {
  let number = occupied.size + 1;
  while (occupied.has(prefix + number)) ++number;
  const id = prefix + number;
  occupied.add(id);
  return id;
}

// The same image can have different IDs in the two snapshots and each placed instance.
const sameImage = (a, b) => a && b && a.sha256 === b.sha256 && a.mediaType === b.mediaType && a.dataBase64 === b.dataBase64;
function placeImage(resource, resources) {
  const match = resources.find(item => sameImage(item, resource));
  if (match) return match.id;
  if (!resource || resources.length >= 16) throw new Error('母版图片不存在或画面图片将超过 16 张。');
  const id = freshId('image-', new Set(resources.map(r => r.id)));
  resources.push({...resource, id});
  return id;
}

function mergeFields(current, old, wanted, target) {
  const memberId = old.id;
  if (old.kind !== wanted.kind) throw new Error('母版成员类型已变化，请先单独核对换型和端子。');
  if (!slotMatches(old.bindingSlot, wanted.bindingSlot))
    throw new Error('母版绑定槽的键、类型、单位或精度已改变，请先核对槽位。');
  const result = {...current, componentRef: {templateId: target.id, memberId}};
  const retained = new Set(fields.filter(key => !equal(current[key], old[key])));
  // Coordinates and bends of a wire form a single route. Preserve hand routing,
  // then let the normal wire reshaper move only the affected ends.
  const coupled = [['fill', 'fillGradient'], ['range', 'zones']];
  if (old.kind === 'wire') coupled.push(placement);
  if (old.kind === 'polygon') coupled.push(['width', 'height', 'points']);
  for (const keys of coupled) if (keys.some(k => retained.has(k))) for (const key of keys) retained.add(key);
  for (const key of fields) {
    if (equal(current[key], wanted[key]) || retained.has(key)) continue;
    if (current.kind !== old.kind && key !== 'text')
      throw new Error('已在本地换型，请先核对图元和接线。');
    if (Object.hasOwn(wanted, key)) result[key] = structuredClone(wanted[key]);
    else delete result[key];
  }
  return result;
}

// The same field may first be kept locally and then moved by endpoint sync.
// Always describe the actual final result, never the intermediate copy.
function describe(changes, live, result, wanted) {
  for (const key of fields) {
    const kept = equal(live[key], result[key]);
    const after = kept ? wanted[key] : result[key];
    if (!equal(live[key], after))
      changes.push(change(live.componentRef.memberId, key, live[key], after, kept));
  }
}

function checkBounds(scene, item) {
  const box = elementBounds(item);
  if (box.left < -1e-6 || box.top < -1e-6 || box.right > scene.width + 1e-6 || box.bottom > scene.height + 1e-6)
    throw new Error('更新后的图元或关联导线超出画布，请先移动实例或扩大画布。');
}

// Insert at the nearest sibling's z-index. Stable sorting preserves all existing
// order, including locked objects elsewhere in the scene.
function placeAdditions(elements, target, added, members) {
  if (!added.size) return elements;
  const ordered = [...target.elements].sort((a, b) => a.layer - b.layer);
  let previous;
  for (const e of ordered) {
    if (members.has(e.id)) previous = members.get(e.id);
    const item = added.get(e.id);
    if (!item) continue;
    const sibling = previous ?? members.get(ordered.find(o => members.has(o.id))?.id);
    if (!sibling) throw new Error('新旧母版没有共同成员，无法确定新图元的图层。');
    item.layer = sibling.layer;
    if (sibling.drawingLayerId) item.drawingLayerId = sibling.drawingLayerId;
    elements.splice(elements.findIndex(el => el.id === sibling.id) + (previous ? 1 : 0), 0, item);
    previous = item;
  }
  return elements;
}

function reconnect(elements, scene, touched, groupId, writable, changes) {
  const items = byId(elements), occupied = new Map(), introduced = new Set();
  // Flag only newly introduced shared pins. Junctions and bus taps are explicitly shareable.
  const before = new Map(scene.elements.filter(e => touched.has(e.id) && e.kind === 'wire').map(e => [e.id, e]));
  for (const e of elements) if (e.kind === 'wire') for (const key of ends) {
    const anchor = e[key];
    if (anchor?.terminal === undefined || items.get(anchor.elementId)?.kind === 'junction') continue;
    const pin = anchor.elementId + '/' + anchor.terminal;
    occupied.set(pin, (occupied.get(pin) ?? 0) + 1);
    if (touched.has(e.id) && !sameWireAnchor(before.get(e.id)?.[key], anchor)) introduced.add(pin);
  }
  for (const pin of introduced) if (occupied.get(pin) > 1) throw new Error('新接线与已有接线共用设备端子，请改用分支节点。');
  return elements.map(e => {
    if (e.kind !== 'wire' || !(e.startAnchor || e.endAnchor)
      || !(touched.has(e.id) || ends.some(key => touched.has(e[key]?.elementId)))) return e;
    const points = ends.map(key => {
      if (!e[key]) return undefined;
      const point = anchorPosition(items.get(e[key].elementId), e[key]);
      if (!point) throw new Error('更新会丢失已有接线或端子，请先核对关联导线。');
      return point;
    });
    if (sameWireAnchor(e.startAnchor, e.endAnchor)) throw new Error('更新后导线两端将指向同一接点。');
    const wire = reshapeWire(e, ...points);
    if (!wire || wire.points.length > 128) throw new Error('关联导线跨度或折点数超限。');
    if (points[0] && points[1] && near(points[0].x, points[1].x) && near(points[0].y, points[1].y))
      throw new Error('更新后导线两端将重合。');
    if (wire === e) return e;
    if (!touched.has(e.id)) {
      if (e.groupId && e.groupId !== groupId) throw new Error('更新会移动其他组的导线，请先核对外部接线。');
      writable(e);
      changes.push(change(e.id, 'externalWire', e.points, wire.points));
    }
    checkBounds(scene, wire);
    return wire;
  });
}

/**
 * Three-way merge against an embedded snapshot. The caller validates the scene
 * before and after the whole batch. Supplying the current snapshot only reports
 * local differences, even on a read-only layer. No input object is modified.
 */
export function mergeMasterInstance(scene, groupId, target, {editableIds} = {}) {
  const group = scene.elements.filter(e => e.groupId === groupId);
  const refs = group.filter(e => e.componentRef);
  const templates = scene.componentTemplates ?? [];
  const base = templates.find(t => t.id === refs[0]?.componentRef.templateId);
  if (!groupId || !base?.master || !target?.master || base.master.id !== target.master.id ||
      !templates.some(t => t.id === target.id && semanticEqual(t, target)))
    throw new Error('找不到当前实例或对应的母版版本。');
  const preview = target.id === base.id;
  if (!preview && target.master.version <= base.master.version) throw new Error('只能更新到同一母版的更高版本。');
  const protectedIds = !preview && scene.drawingLayers?.some(l => l.hidden || l.locked)
    ? editorLayers(scene).protectedIds : null;
  if (Array.isArray(editableIds)) editableIds = new Set(editableIds);
  function writable(e) {
    if (protectedIds?.has(e.id) || (editableIds && !editableIds.has(e.id)))
      throw new Error('实例或关联导线位于隐藏、锁定或未独显的图层。');
  }
  if (!preview) group.forEach(writable);
  const baseline = byId(base.elements), incoming = byId(target.elements);
  const members = new Map(refs.map(e => [e.componentRef.memberId, e]));
  if (refs.length !== members.size || refs.some(e => e.componentRef.templateId !== base.id || !baseline.has(e.componentRef.memberId)))
    throw new Error('实例成员重复或引用了不同的母版版本。');
  const offset = translation(refs, baseline);
  const ids = new Map(refs.map(e => [e.componentRef.memberId, e.id]));
  let occupied;
  for (const e of target.elements) if (!baseline.has(e.id)) {
    occupied ??= new Set(scene.elements.map(e => e.id));
    ids.set(e.id, freshId('member-', occupied));
  }

  const changes = [], edits = new Map(), desired = new Map(), added = new Map(), resources = [...scene.resources];
  const previousImages = byId(base.resources), nextImages = byId(target.resources), liveImages = byId(scene.resources);
  for (const e of group) if (!e.componentRef) changes.push(change(e.id, 'added', e.kind, undefined, true));
  for (const [memberId, e] of baseline) {
    const live = members.get(memberId), incomingMember = incoming.get(memberId);
    if (!live) {
      if (incomingMember) changes.push(change(memberId, 'removed', undefined, incomingMember.kind, true));
      continue;
    }
    const old = atInstance(e, offset, ids);
    const localImage = e.kind === 'image' && !sameImage(previousImages.get(e.resourceId), liveImages.get(live.resourceId));
    if (!incomingMember) {
      if (localFields.some(key => Object.hasOwn(live, key)) || live.bindingSlot)
        throw new Error('待删除成员仍有绑定、槽位、设备或画面跳转。');
      if (offset.ambiguous || localImage || fields.some(k => !equal(live[k], old[k])))
        throw new Error('待删除成员存在本地改动或外部接线。');
      edits.set(live.id, null);
      changes.push(change(memberId, 'removed', live.kind, undefined));
      continue;
    }
    const wanted = atInstance(incomingMember, offset, ids);
    if (offset.ambiguous && (!near(old.x, wanted.x) || !near(old.y, wanted.y)))
      throw new Error('实例成员的位移不一致，无法确定新布局的原点。');
    for (const key of ends) if (incomingMember[key] && !wanted[key] && !semanticEqual(incomingMember[key], e[key]))
      throw new Error('新接线的目标成员已在实例中删除。');
    const next = preview ? live : mergeFields(live, old, wanted, target);
    if (preview) describe(changes, live, live, wanted);
    else desired.set(memberId, wanted);
    if (e.kind === 'image') {
      const image = nextImages.get(wanted.resourceId);
      if (!sameImage(liveImages.get(live.resourceId), image)) {
        if (!preview && !localImage) next.resourceId = placeImage(image, resources);
        changes.push(change(memberId, 'resourceId', live.resourceId, localImage ? wanted.resourceId : next.resourceId, !!localImage));
      }
    }
    edits.set(live.id, next);
  }
  if (preview) return {scene, changes};

  for (const e of target.elements) {
    if (baseline.has(e.id)) continue;
    if (offset.ambiguous) throw new Error('实例成员的位移不一致，无法确定新增图元的位置。');
    if (localFields.some(key => Object.hasOwn(e, key))) throw new Error('母版成员不能携带实际绑定、设备或跳转。');
    const item = atInstance(structuredClone(e), offset, ids);
    if (ends.some(key => e[key] && !item[key])) throw new Error('新接线的目标成员已在实例中删除。');
    item.id = ids.get(e.id);
    item.groupId = groupId;
    item.componentRef = {templateId: target.id, memberId: e.id};
    if (item.kind === 'image') item.resourceId = placeImage(nextImages.get(e.resourceId), resources);
    added.set(e.id, item);
    changes.push(change(e.id, 'added', undefined, item.kind));
  }

  const retained = scene.elements.map(e => edits.has(e.id) ? edits.get(e.id) : e).filter(Boolean);
  if (retained.length < scene.elements.length)
    checkRemovedSources(retained, new Set([...edits].filter(([,e]) => !e).map(([id]) => id)));
  if (retained.length + added.size > 2000) throw new Error('更新后画面将超过 2000 个图元。');
  const kept = new Map([...members].filter(([id]) => incoming.has(id)));
  const placed = placeAdditions(retained, target, added, kept);
  const routeFields = [...placement, ...ends];
  const routeChanged = added.size || refs.some(e => {
    const next = edits.get(e.id);
    return !next || routeFields.some(k => !equal(e[k], next[k]));
  });
  const elements = routeChanged ? reconnect(placed, scene, new Set(ids.values()), groupId, writable, changes) : placed;
  const slots = new Map();
  for (const item of elements) {
    if (item.groupId !== groupId) continue;
    const slot = item.bindingSlot;
    if (slot) {
      if (slots.has(slot.key) && !semanticEqual(slot, slots.get(slot.key)))
        throw new Error('更新后同名绑定槽的设置不一致，请先核对槽位。');
      slots.set(slot.key, slot);
    }
    if (!item.componentRef) continue;
    checkBounds(scene, item);
    const memberId = item.componentRef.memberId, live = members.get(memberId);
    if (live) describe(changes, live, item, desired.get(memberId));
  }
  if (!elements.some(e => e.groupId === groupId && e.componentRef)) throw new Error('更新后实例将没有母版成员。');
  return {scene: {...scene, elements, resources}, changes};
}
