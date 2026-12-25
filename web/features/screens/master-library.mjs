import {randomUuid} from '../../shared/crypto/browser-crypto.mjs';
import {captureComponent, validateComponent} from './components.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {validateScene} from './model.mjs';
import {remapWireAnchors} from './wire-anchors.mjs';

const fresh = prefix => prefix + '-' + randomUuid();
const snapshots = scene => scene.componentTemplates ?? [];
export const versionsOf = (scene, id) => snapshots(scene).filter(t => t.master?.id === id)
  .sort((a, b) => b.master.version - a.master.version);

export function masterHeads(scene) {
  const heads = new Map();
  for (const t of snapshots(scene)) {
    if (t.master && (heads.get(t.master.id)?.master.version ?? 0) < t.master.version) heads.set(t.master.id, t);
  }
  return [...heads.values()];
}

export function checkedScene(scene) {
  const errors = validateScene(scene);
  if (errors.length) throw new Error(errors.slice(0, 2).join('；'));
  return scene;
}

// The same immutable snapshot has the same ID on every drawing. Matching by display name,
// member order, or version number alone could silently combine two independent revisions.
export function includeSnapshot(scene, snapshot) {
  if (!snapshot?.master) throw new Error('请选择带版本的组件母版。');
  const existing = snapshots(scene).find(t => t.id === snapshot.id ||
    (t.master?.id === snapshot.master.id && t.master.version === snapshot.master.version));
  if (existing) {
    if (!semanticEqual(existing, snapshot)) throw new Error('母版标识或同一版本存在不同内容，不能合并。');
    return scene;
  }
  return {...scene, componentTemplates: [...snapshots(scene), snapshot]};
}

function normalizeMembers(template, ids) {
  return template.elements.slice().sort((a, b) => a.layer - b.layer).map((e, layer) => {
    const {groupId, ...member} = remapWireAnchors(e, ids);
    return {...member, id: ids.get(e.id), layer};
  });
}

// From a selection, preserve its field bindings in place. Use template-only member IDs
// in the snapshot, including wire references to other selected members.
export function fromSelection(scene, ids, base = null) {
  const template = captureComponent(scene, ids, base?.name ?? '新组件母版');
  const lookup = new Map(scene.elements.map(e => [e.id, e]));
  const selected = template.elements.map(e => lookup.get(e.id));
  const groups = new Set(selected.map(e => e.groupId).filter(Boolean));
  const linked = selected.filter(e => e.componentRef);
  if (groups.size > 1 || (scene.navigation && groups.has(scene.navigation.groupId)))
    throw new Error('请只选一个设备组，可同时选择要加入的独立图元。导航组不能用作母版。');
  if (!base && linked.length) throw new Error('选区已关联母版，可在对应母版上用实例修订。');
  if (base && (!linked.length || linked.some(e => e.componentRef.templateId !== base.id)))
    throw new Error('请先选中此母版的最新版本实例。');
  const memberIds = new Map(selected.map(e => [e.id, e.componentRef?.memberId ?? fresh('member')]));
  const draft = {...template, elements: normalizeMembers(template, memberIds),
    master: {id: base?.master.id ?? fresh('master'), version: (base?.master.version ?? 0) + 1}};
  // Capturing a placed image gives it an instance-local resource key. Restore the
  // template key for the same content so it does not masquerade as an image edit.
  if (base) {
    const resources = new Map(), byId = new Map(template.resources.map(r => [r.id, r]));
    for (const e of draft.elements) if (e.kind === 'image') {
      const resource = byId.get(e.resourceId);
      const original = base.resources.find(r => r.sha256 === resource.sha256 && r.dataBase64 === resource.dataBase64);
      if (original) e.resourceId = original.id;
      const prior = resources.get(e.resourceId);
      if (prior && prior.dataBase64 !== resource.dataBase64) throw new Error('图片标识重复，请更换图片后重试。');
      resources.set(e.resourceId, original || resource);
    }
    draft.resources = [...resources.values()];
  }
  return {draft, base, groupId: [...groups][0] ?? fresh('group'), memberIds};
}

export function fromTemplate(template) {
  const {builtin, ...data} = template;
  const base = data.master ? data : null;
  const master = {id: base?.master.id ?? fresh('master'), version: (base?.master.version ?? 0) + 1};
  return {base, draft: {...data, id: fresh('snapshot'), master}};
}

export function snapshotChanges(base, draft) {
  const changes = [];
  const old = new Map(base.elements.map(e => [e.id, e]));
  if (base.name !== draft.name) changes.push({field:'name', before:base.name, after:draft.name});
  for (const e of draft.elements) {
    const prior = old.get(e.id);
    if (!prior) changes.push({memberId:e.id, field:'added', after:e.kind});
    else for (const field of new Set([...Object.keys(prior), ...Object.keys(e)])) {
      if (['layer', 'groupId'].includes(field) || semanticEqual(prior[field], e[field])) continue;
      changes.push({memberId:e.id, field, before:prior[field], after:e[field]});
    }
    if (prior?.kind === 'image' && prior.resourceId === e.resourceId) {
      const before = base.resources.find(r => r.id === e.resourceId);
      const after = draft.resources.find(r => r.id === e.resourceId);
      if (!semanticEqual(before, after)) changes.push({memberId:e.id, field:'resourceId', before:before?.sha256, after:after?.sha256});
    }
    old.delete(e.id);
  }
  for (const e of old.values()) changes.push({memberId:e.id, field:'removed', before:e.kind});
  return changes;
}

export function saveSnapshot(scene, {draft, base, groupId, memberIds}) {
  if (!draft.name.trim()) throw new Error('请填写母版名称。');
  const snapshot = {...draft, name:draft.name.trim()};
  if (base) {
    if (!semanticEqual(versionsOf(scene, base.master.id)[0], base)
      || snapshot.master.id !== base.master.id || snapshot.master.version !== base.master.version + 1)
      throw new Error('母版版本已变化，请重新打开修订。');
    if (!snapshotChanges(base, snapshot).length) throw new Error('母版没有变化。');
  }
  const errors = validateComponent(snapshot);
  if (errors.length) throw new Error(errors[0]);
  const next = includeSnapshot(scene, snapshot);
  if (!memberIds) return checkedScene(next);
  const members = new Map(snapshot.elements.map(e => [e.id, e]));
  // Only the instance used as the source gets the new revision here. No other
  // instances are upgraded until the user reviews and applies their differences.
  return checkedScene({...next, elements: scene.elements.map(e => {
    if (!memberIds.has(e.id)) return e;
    const memberId = memberIds.get(e.id);
    const result = {...e, groupId, componentRef:{templateId:snapshot.id, memberId}};
    const slot = members.get(memberId).bindingSlot;
    if (slot && !result.bindingSlot) result.bindingSlot = structuredClone(slot);
    return result;
  })});
}

export function detachInstance(scene, groupId) {
  return {...scene, elements:scene.elements.map(e => {
    if (e.groupId !== groupId || !e.componentRef) return e;
    const {componentRef, ...independent} = e;
    return independent;
  })};
}

export function deleteMaster(scene, id) {
  const ids = new Set(versionsOf(scene, id).map(t => t.id));
  if (scene.elements.some(e => ids.has(e.componentRef?.templateId)))
    throw new Error('母版仍有关联实例，请先解除关联。');
  return {...scene, componentTemplates:snapshots(scene).filter(t => !ids.has(t.id))};
}

export function removeHistoricSnapshot(scene, snapshot) {
  const versions = versionsOf(scene, snapshot.master.id);
  if (!versions.slice(1).some(t => semanticEqual(t, snapshot))) throw new Error('只能移除已有的历史版本。');
  if (scene.elements.some(e => e.componentRef?.templateId === snapshot.id)) throw new Error('此版本仍被当前画面引用。');
  return {...scene, componentTemplates:snapshots(scene).filter(t => t.id !== snapshot.id)};
}
