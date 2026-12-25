import {validateScene} from './model.mjs';
import {editorLayers} from './drawing-layers.mjs';
import {canConnect, portOf, reciprocal} from './electrical-model.mjs';

export function configureElectrical(scene,id,settings,linkScreenId) {
  if (editorLayers(scene).protectedIds.has(id)) throw new Error('请先显示并解锁端口所在图层及同组图元。');
  const next = {...scene,elements:scene.elements.map(e => {
    if (e.id !== id) return e;
    const item = {...e};
    if (portOf(e)) delete item.linkScreenId;
    if (settings) item.electrical = settings;
    else delete item.electrical;
    if (linkScreenId) item.linkScreenId = linkScreenId;
    return item;
  })};
  const errors = validateScene(next);
  if (errors.length) throw new Error(errors[0]);
  return next;
}

export function portBatch(local,remote,{id,peerId,terminal,peerTerminal,voltageV,disconnect=false}) {
  const a = local.scene, b = remote.scene;
  if (!a.projectId || a.projectId !== b.projectId || a.screenId === b.screenId || !local.revisionId ||
      local.revisionId !== remote.revisionId || !local.revisionRowVersion || local.revisionRowVersion !== remote.revisionRowVersion)
    throw new Error('画面范围或草稿版本已变化，请重新读取。');
  const left = a.elements.find(e => e.id === id), right = b.elements.find(e => e.id === peerId);
  if (!left || !right) throw new Error('找不到接线端口。');
  if (disconnect) {
    if (!reciprocal(a,left,b) || left.electrical.peerId !== right.id) throw new Error('跨图端口没有双向对应。');
  } else {
    if (!canConnect(a,left) || !canConnect(b,right)) throw new Error('端口已占用或不支持接线。');
    for (const [element,n] of [[left,terminal],[right,peerTerminal]]) {
      if (element.electrical && (element.electrical.voltageV !== voltageV || element.electrical.terminal !== n))
        throw new Error('两端额定电压或端子与已有节点不符，请先核对电气属性。');
    }
  }
  function write(doc,e,n,other,otherId) {
    const settings = disconnect ? {role:'node',voltageV:e.electrical.voltageV,terminal:e.electrical.terminal} :
      {role:'port',terminal:n,voltageV,peerId:otherId};
    return {...doc,scene:configureElectrical(doc.scene,e.id,settings,disconnect ? undefined : other.screenId)};
  }
  return [write(local,left,terminal,b,peerId),write(remote,right,peerTerminal,a,id)];
}
