import {validId} from '../data/model.mjs';

export const sourceTypes = ['busbar','junction','generator','acSource','dcSource','battery'];
export const nodeTypes = ['busbar','junction','terminal'];
export const portOf = e => e?.electrical?.role === 'port';
export const ports = scene => scene.elements.filter(portOf);
export const numbers = kind => kind === 'busbar' ? [0] : ['generator','junction'].includes(kind) ? [1] : [1,2];
export const portLabel = n => n === 0 ? '整段母线' : '端子 '+n;
export const voltageLabel = v => v >= 1000 ? (v / 1000)+' kV' : v+' V';
export const eligible = (scene,e) => !scene.collector && !!e && !e.panel && !e.componentRef && !e.bindingSlot &&
  !(scene.navigation && scene.navigation.groupId === e.groupId) &&
  (nodeTypes.includes(e.kind) || sourceTypes.includes(e.kind));
export const canConnect = (scene,e) => eligible(scene,e) && nodeTypes.includes(e.kind) &&
  !e.linkScreenId && (!e.electrical || e.electrical.role === 'node');

function electricalError(scene,e) {
  const a = e.electrical;
  if (!eligible(scene,e) || !a || typeof a !== 'object' || Array.isArray(a) ||
      !['source','node','port'].includes(a.role) ||
      !(a.role === 'source' ? sourceTypes : nodeTypes).includes(e.kind))
    return '电气角色只适用于普通画面的独立端子、母线、分支节点或电源。';
  if (Object.keys(a).length !== (a.role === 'node' ? 3 : 4) || !numbers(e.kind).includes(a.terminal) ||
      !Number.isInteger(a.voltageV) || a.voltageV < 1 || a.voltageV > 2000000)
    return '请核对端子编号、额定电压和电气属性字段。';
  if (a.role === 'port') {
    if (!validId(a.peerId) || !validId(e.linkScreenId) || scene.screenId === e.linkScreenId)
      return '跨图端口需要其他画面上的对应图元。';
  } else if (Object.hasOwn(e,'linkScreenId')) return '电气节点和电源不能同时设置普通跳转。';
  if (a.role === 'source' && (!Number.isFinite(a.threshold) || a.threshold < 0 || a.threshold > 1e12 ||
      Object.hasOwn(e,'binding') && e.binding?.property !== 'value'))
    return '电源需要数值绑定或暂不绑点，阈值应在 0～10¹² 之间。';
  return '';
}

export function validateElectrical(scene,error) {
  let count = 0;
  if (!Array.isArray(scene.elements)) return;
  scene.elements.slice(0,2000).forEach((e,i) => {
    if (!e || !Object.hasOwn(e,'electrical')) return;
    const message = electricalError(scene,e);
    if (message) error('elements['+i+'].electrical', message);
    if (portOf(e)) count++;
  });
  if (count > 16) error('elements','每张画面最多 16 个跨图端口。');
}

export function reciprocal(scene,e,peer,target = peer?.elements.find(t => t.id === e.electrical?.peerId)) {
  return portOf(e) && portOf(target) && target.id === e.electrical.peerId && peer.projectId === scene.projectId && peer.screenId !== scene.screenId &&
    e.linkScreenId === peer.screenId && target.linkScreenId === scene.screenId && target.electrical.peerId === e.id &&
    e.electrical.voltageV === target.electrical.voltageV;
}

// Local undo cannot revert a peer committed on a second drawing.
export function ensureSamePorts(before,after) {
  const signature = scene => JSON.stringify(ports(scene).map(e => [e.id,e.kind,e.linkScreenId,
    e.electrical.peerId,e.electrical.terminal,e.electrical.voltageV]).sort(([a],[b]) => a.localeCompare(b)));
  if (signature(before) !== signature(after)) throw new Error('跨图端口需在“跨图接线”中成对建立或解除。');
}
