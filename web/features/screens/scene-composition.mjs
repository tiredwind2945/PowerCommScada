import {ports, reciprocal} from './electrical-model.mjs';
import {elementReferences, ORDINARY_SCREEN_POINTS} from './collector.mjs';

export const panelLimits = Object.freeze({history:4, alarms:2, embed:4});
export const panelTitles = Object.freeze({history:'历史趋势', alarms:'告警列表', embed:'嵌入子画面'});
export const historyWindows = Object.freeze([15, 60, 360, 1440]);
export const alarmSeverities = Object.freeze({all:'全部级别',critical:'紧急',major:'重要',warning:'一般',information:'提示',unclassified:'未分级'});
export const embeds = scene => scene.elements.filter(e => e.panel?.type === 'embed');
const own = (obj,key) => Object.hasOwn(obj,key);

function panelError(scene, e) {
  const p = e.panel;
  if (e.kind !== 'rectangle' || e.rotation !== 0 || ['displayRules','componentRef','bindingSlot','statusBindings','equipmentId','fillGradient'].some(k => own(e,k)))
    return '运行面板需要未旋转的独立矩形，不能附加动态规则、设备、渐变、母版或槽位。';
  if (!p || typeof p !== 'object' || Array.isArray(p) || typeof p.type !== 'string' || !own(panelLimits,p.type)) return '面板类型无效。';
  if (p.type !== 'embed' && own(e,'linkScreenId')) return '此面板不能设置跳转。';
  if (p.type !== 'history' && own(e,'binding')) return '仅历史趋势可绑定数值点。';
  if (p.type === 'history') {
    if (Object.keys(p).length !== 2 || !historyWindows.includes(p.minutes) || own(e,'binding') && e.binding?.property !== 'value')
      return '历史趋势需要有效的时间窗和数值绑定。';
  } else if (p.type === 'alarms') {
    if (Object.keys(p).length !== 4 || typeof p.severity !== 'string' || !own(alarmSeverities,p.severity)
      || typeof p.unconfirmed !== 'boolean' || !Number.isInteger(p.rows) || p.rows < 1 || p.rows > 12)
      return '请检查告警级别、确认状态和行数。';
  } else if (Object.keys(p).length !== 1 || !e.linkScreenId || e.linkScreenId === scene.screenId)
    return '请选择其他画面作为嵌入目标。';
  return '';
}

export function validatePanels(scene, error) {
  const counts = {history:0,alarms:0,embed:0};
  if (!Array.isArray(scene.elements)) return;
  scene.elements.slice(0,2000).forEach((e,i) => {
    if (!e) return;
    if ((own(e,'panel') || own(e,'displayRules')) && (scene.collector || scene.navigation && e.groupId === scene.navigation?.groupId))
      error('elements[' + i + ']', '集电图和底部导航不能设置运行面板或动态规则。');
    if (!own(e,'panel')) return;
    const message = panelError(scene,e);
    if (message) error('elements[' + i + '].panel', message);
    else counts[e.panel.type]++;
  });
  for (const key of Object.keys(counts)) if (counts[key] > panelLimits[key])
    error('elements', '每张图最多放置 ' + panelLimits[key] + ' 个' + panelTitles[key] + '。');
}

// Graph edges are actual embeds only. Navigation links may legitimately run in both directions.
// Each unique document gets its own authorized subscription. Expanded edges count every placement.
export async function resolveComposition(root, client, {published = false, signal, partial = false} = {}) {
  const records = new Map(), issues = new Map();
  const {projectId} = root.scene;
  let children = 0, points = 0, histories = 0, alarms = 0;
  function account(doc,visible = true) {
    const {scene} = doc;
    if (scene.collector) throw new Error('集电专图不能嵌入普通画面。');
    records.set(scene.screenId,doc);
    points += elementReferences(scene.elements).length;
    if (visible) histories += scene.elements.filter(e => e.panel?.type === 'history').length;
    if (visible) alarms += scene.elements.filter(e => e.panel?.type === 'alarms').length;
    if (points > ORDINARY_SCREEN_POINTS) throw new Error('主图与子图合计超过 ' + ORDINARY_SCREEN_POINTS + ' 个订阅点。');
    if (histories > panelLimits.history || alarms > panelLimits.alarms) throw new Error('主图与子图合计最多 4 个历史趋势、2 个告警列表。');
  }
  async function read(id,visible) {
    if (issues.has(id)) return null;
    if (records.has(id)) return records.get(id);
    if (records.size + issues.size >= 9) throw new Error('主图、嵌入和跨图接线合计最多 9 张画面。');
    let child;
    try {
      child = await client.get(id,published,signal);
    } catch (error) {
      if (!partial || error.status === 401 || signal?.aborted) throw error;
      const name = visible ? '子画面' : '对端画面';
      issues.set(id,name + (error.status === 403 ? '访问已受限' : '暂不可用'));
      return null;
    }
    if (signal?.aborted) throw new Error('已取消读取。');
    if (child.scene?.projectId !== projectId || child.scene?.screenId !== id || !root.revisionId ||
        child.revisionId !== root.revisionId || (!published && child.revisionRowVersion !== root.revisionRowVersion))
      throw new Error('子画面范围或修订已变化，请重新读取。');
    account(child,visible);
    return child;
  }
  async function visit(doc, path) {
    for (const el of embeds(doc.scene)) {
      const id = el.linkScreenId;
      if (path.includes(id)) throw new Error('检测到循环嵌入（' + [...path,id].join(' → ') + '）。');
      if (path.length >= 3) throw new Error('嵌入深度最多 3 层，含主图。');
      if (++children > 8) throw new Error('展开后最多显示 8 个子画面。');
      const child = await read(id,true);
      if (!child) continue;
      await visit(child,[...path,id]);
    }
  }
  account(root);
  await visit(root,[root.scene.screenId]);
  const visible = new Set(records.keys());
  // Electrical edges are bidirectional. Follow only ports from remote-only
  // drawings, never loading their embedded panels or treating a ring as recursion.
  for (const {scene} of records.values()) {
    for (const port of ports(scene)) {
      const peer = await read(port.linkScreenId,false);
      if (peer && !reciprocal(scene,port,peer.scene))
        throw new Error('跨图端口没有双向对应，或额定电压不一致。');
    }
  }
  return {root, visible, documents:[...records.values()], issues, children, points, histories, alarms};
}

// Clipboard snippets must be self-contained. Duplicates on the same drawing may
// still read an explicitly referenced source outside the copied group.
export function remapDisplaySources(element, idMap, sameScene = true) {
  if (!element.displayRules) return element;
  return {...element, displayRules:element.displayRules.map(rule => ({...rule, conditions:rule.conditions.map(c => {
    if (!c.elementId) return c;
    if (!idMap.has(c.elementId)) {
      if (sameScene) return c;
      throw new Error('动态条件引用选区外的图元，请一并选中条件来源。');
    }
    return {...c, elementId:idMap.get(c.elementId)};
  })}))};
}

export function checkRemovedSources(retained, removed) {
  if (retained.some(e => e.displayRules?.some(rule => rule.conditions.some(c => removed.has(c.elementId)))))
    throw new Error('有动态条件仍引用待删除图元，请先调整条件或一并删除使用方。');
}
