import {layoutStandard,standardSymbols,standardPitch as pitch,standardTapInset as inset} from './standard-layout.mjs';
import {applyStandardLayout} from './standard-update.mjs';
import {primaryLead} from './primary-layout.mjs';
import {anchorPosition} from './wire-anchors.mjs';

const nodeId=(b,role)=>b?.nodes.find(n=>n.role===role)?.nodeId;
const deviceId=(b,role)=>b?.devices.find(d=>d.role===role)?.equipmentId;
const centerX=e=>e.x+e.width/2;
const centerY=e=>e.y+e.height/2;
const fail=message=>{throw Error(message);};

// Only persisted identities are used here. In particular the v2 breaker is
// still attached to 'end', while its readings belong below the new 'tail'.
export function schemePointPlan({templateId,bays}) {
  const sections=bays.filter(b=>b.kind==='bus').sort((a,b)=>a.section-b.section).map(bus=>{
    const group=bays.filter(b=>b.section===bus.section);
    const incoming=group.find(b=>b.kind==='incoming');
    const feeders=group.filter(b=>b.kind==='feeder').map(b=>({
      number:b.name,breakerId:deviceId(b,'breaker'),isolatorId:deviceId(b,'isolator'),
      middleId:nodeId(b,'middle'),endId:nodeId(b,'end'),
      selectorBId:deviceId(b,'selectorB'),lineIsolatorId:deviceId(b,'lineIsolator'),tailId:nodeId(b,'tail')
    }));
    return {nodeId:nodeId(bus,'bus'),spares:bus.spares,feeders,
      incoming:incoming && {equipmentId:deviceId(incoming,'breaker'),sourceId:nodeId(incoming,'source'),hvId:nodeId(incoming,'hv')}};
  });
  return {templateId,sections,tieId:deviceId(bays.find(b=>['tie','bridge'].includes(b.kind)),'breaker')};
}

// The first bus's pin projects through the second bus without making a
// contact there. No other objects are omitted from the obstacle router.
// At the selector junction approach horizontally from opposite sides.
export function doubleRouter(plan) {
  const bars=new Set(plan.sections.map(s=>s.nodeId)),selectors=new Map();
  for (const f of plan.sections[0].feeders) {
    selectors.set(f.isolatorId,f.middleId);
    selectors.set(f.selectorBId,f.middleId);
  }
  return (device,terminal,node,hosts,previous)=>{
    const obstacles=bars.has(terminal.nodeId) ?
      hosts.filter(e=>e.kind!=='busbar' || !bars.has(e.primaryRef?.nodeId)) : hosts;
    const wire=primaryLead(device,terminal,node,obstacles,previous);
    if (selectors.get(device.equipmentId)!==terminal.nodeId) return wire;
    const start=wire.points[0],end=wire.points.at(-1);
    if (end.y<=0 || !end.x) fail('双母线选择开关的汇合点应在两开关之间的下方，请重排。');
    return {...wire,width:Math.max(1,Math.abs(end.x)),height:Math.max(1,end.y),
      points:[start,{x:start.x,y:end.y},end]};
  };
}

function layoutComplex(directory,scheme,plan,route) {
  const {templateId,sections,tieId}=plan;
  const parallel=templateId==='double',bridge=templateId.endsWith('Bridge');
  const {node,device,feeder,finish}=standardSymbols(directory,scheme.stationId);
  const buses=[],supply=[],columns=[];
  const base=bridge?640:parallel?416:240;
  const bay=(kind,i)=>scheme.bays.find(b=>b.section===i && b.kind===kind);
  const nodeAt=(x,y,id,offset)=>node(id,x,y,null,offset);
  function winding(b,x,y,high,low) {
    const medium=nodeId(b,'medium'),id=deviceId(b,'transformer');
    if (medium) {
      const transformer=device(id,'threeWindingTransformer',x,y,high,medium,false,low);
      // Use the actual symbol's secondary pin offsets, including T3's tap.
      const pin=n=>anchorPosition(transformer,{elementId:transformer.id,terminal:n}).x;
      nodeAt(pin(2),y+108,medium,{dx:-142});
      if (!bridge) nodeAt(pin(3),y+108,low);
    } else {
      device(id,'transformer',x,y,high,low);
      if (!bridge) nodeAt(x,y+108,low);
    }
  }

  // A double bus shares a single grid. Reserve two lanes for each pair of
  // selectors and keep the coupler's measurement block free between buses.
  let left=216;
  for (const [i,s] of sections.entries()) {
    const group=parallel?[0,1]:[i];
    const devices=group.flatMap(j=>[!bridge && bay('transformer',j),bay('pt',j),bay('earth',j)]).filter(Boolean);
    let offset=parallel?2:0;
    const branches=devices.map(b=>{
      const extra=nodeId(b,'medium')?1:0;
      offset+=1+extra;
      return {b,x:left+inset+(offset-1)*pitch};
    });
    const first=left+inset+offset*pitch;
    const lanes=parallel?2:1;
    const count=Math.max(bridge?2:parallel && sections.some(s=>s.incoming)?5:1,
      offset+lanes*((parallel?sections[0]:s).feeders.length+group.reduce((n,j)=>n+sections[j].spares,0)));
    const width=(count-1)*pitch+2*inset;
    const y=parallel && !i?240:base;
    if (left+width+192>10000) fail('方案总宽超过 10000，请减少间隔、预留列或拆图。');
    const bus={left,width,labelX:!i || parallel?left-176:left+width+16,labelY:y-14};
    buses.push(bus);
    columns.push({branches,first,lanes});
    node(s.nodeId,left,y,bus);
    supply.push(left+(count===1?96:inset+pitch/2+(parallel && i?2*pitch:0)));
    if (!parallel) left+=width+(bridge?448:320);
  }
  for (const [i,s] of sections.entries()) {
    const inc=s.incoming,x=supply[i];
    if (bridge) {
      nodeAt(x,72,inc.sourceId,{dy:-36});
      device(inc.equipmentId,'breaker',x,192,inc.sourceId,inc.hvId);
      nodeAt(x,312,inc.hvId,{dy:-36});
      winding(bay('transformer',i),x,444,inc.hvId,s.nodeId);
    } else if (inc) {
      nodeAt(x,52,inc.sourceId);
      device(inc.equipmentId,'breaker',x,132,inc.sourceId,s.nodeId);
    }
    if (parallel && i) continue;
    const {branches,first,lanes}=columns[i];
    for (const {b,x} of branches) {
      const bar=sections[b.section].nodeId;
      if (b.kind==='transformer') winding(b,x,base+104,bar,nodeId(b,'low'));
      else if (b.kind==='earth') device(deviceId(b,'earth'),'earthingSwitch',x,base+88,bar);
      else {
        const tap=nodeId(b,'tap');
        device(deviceId(b,'fuse'),'fuse',x,base+88,bar,tap);
        nodeAt(x,base+166,tap);
        device(deviceId(b,'pt'),'voltageTransformer',x,base+256,tap);
      }
    }
    s.feeders.forEach((f,j)=>feeder(f,first+j*lanes*pitch+(parallel?pitch/2:0),
      base,s.nodeId,parallel && sections[1].nodeId));
  }
  if (bridge) {
    const inner=templateId==='innerBridge';
    const end=i=>inner?sections[i].incoming.hvId:sections[i].incoming.sourceId;
    device(tieId,'breaker',(supply[0]+supply[1])/2,inner?312:72,end(0),end(1),true);
  } else if (parallel) {
    device(tieId,'breaker',buses[0].left+inset,328,sections[0].nodeId,sections[1].nodeId);
  } else if (tieId) {
    device(tieId,'breaker',buses[1].left-160,base,sections[0].nodeId,sections[1].nodeId,true);
  }
  return finish(route);
}

// Anchor a missing member to its own bay. The old line end is the datum
// for an upgrade, even if the operator moved that feeder or its labels.
function alignScheme(scheme,scene,targets) {
  const before=new Map(scene.elements.map(e=>[e.id,e])),geometry=new Map(),owners=new Map();
  const symbols=new Map(),host=e=>e.equipmentId?'d/'+e.equipmentId:'n/'+e.primaryRef.nodeId;
  for (const b of scheme.bays) {
    for (const n of b.nodes) owners.set('n/'+n.nodeId,b);
    for (const d of b.devices) owners.set('d/'+d.equipmentId,b);
  }
  const origins=new Map(),buses=new Map();
  for (const e of targets) {
    if (!['node','device'].includes(e.primaryRef.role)) continue;
    const key=host(e),b=owners.get(key);
    symbols.set(key,e);
    if (!before.has(e.id)) continue;
    if (!origins.has(b) || e.primaryRef.nodeId && nodeId(b,'end')===e.primaryRef.nodeId) origins.set(b,e);
    if (b.kind==='bus') buses.set(b.section,e);
  }
  for (const e of targets) {
    if (e.primaryRef.role==='lead') continue;
    if (before.has(e.id)) {
      geometry.set(e.id,before.get(e.id));
      continue;
    }
    const key=host(e),b=owners.get(key),self=symbols.get(key);
    const ref=before.has(self.id)?self:origins.get(b) || buses.get(b.section) || buses.values().next().value;
    if (!ref) fail('无法确定原图的间隔位置，请使用重排。');
    const prior=before.get(ref.id);
    geometry.set(e.id,{...e,x:e.x+centerX(prior)-centerX(ref),y:e.y+centerY(prior)-centerY(ref)});
  }
  return geometry;
}

export function planSchemeDrawing(scene,directory,scheme,{layers,mode='append',previous}={}) {
  if (!['append','reflow'].includes(mode)) fail('请选择补缺或重排。');
  if (previous && (previous.instanceId!==scheme.instanceId || previous.stationId!==scheme.stationId ||
      previous.templateId!==scheme.templateId)) fail('升级前后的方案不一致，请重新选择。');
  const plan=schemePointPlan(scheme);
  const simple=['single','sectioned'].includes(plan.templateId) &&
    !scheme.bays.some(b=>['transformer','pt','earth'].includes(b.kind));
  const route=plan.templateId==='double'?doubleRouter(plan):primaryLead;
  const layout=simple ? layoutStandard(directory,scheme.stationId,plan) : layoutComplex(directory,scheme,plan,route);
  // Reject a stale, partial or ambiguous projection before touching the page.
  const expected=new Map(scheme.bays.flatMap(b=>b.devices.flatMap(d=>
    d.terminals.map(t=>[d.equipmentId+'/'+t.terminalId,t.nodeId]))));
  for (const e of layout.elements) if (e.primaryRef.role==='lead') {
    const key=e.equipmentId+'/'+e.primaryRef.terminalId;
    if (expected.get(key)!==e.primaryRef.nodeId) fail('方案端子已变更，请先核对一次接线。');
    expected.delete(key);
  }
  if (expected.size) fail('方案中有未绘制的端子，请核对接线。');
  return applyStandardLayout(scene,directory,plan,layout,{layers,mode,
    align:(original,targets)=>alignScheme(scheme,original,targets),route});
}
