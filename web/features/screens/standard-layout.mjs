import {primaryWiringErrors} from '../equipment/primary-wiring.mjs';
import {createElement} from './model.mjs';
import {primaryCaption,primaryLead} from './primary-layout.mjs';
import {voltageLabel} from './electrical-model.mjs';
import {elementBounds} from './geometry.mjs';
import {anchorPosition} from './wire-anchors.mjs';

// Expansion uses the same column grid as initial placement. A spare column
// extends only the physical bus, never the wiring model or the device count.
export const standardPitch=192, standardTapInset=64;
const busY=240, tieGap=240, padding=24;
const margin=split=>104+(split?standardPitch:0);
// Allow for the rightmost label when a single column has an offset supply.
export function standardColumnLimit(sectionCount) {
  const split=sectionCount===2;
  const available=10000-margin(split)-padding-110-(split?tieGap:0);
  return sectionCount+Math.floor((available-2*standardTapInset*sectionCount)/standardPitch);
}
const busInk='#1c518a', conductor='#344f6c';
const fail=message=>{throw new Error(message);};

function sectionsFor(plan) {
  const sections=plan?.sections;
  if (!Array.isArray(sections) || ![1,2].includes(sections.length))
    fail('请选择单母线或两段单母线。');
  const split=sections.length===2;
  if (split!==!!plan.tieId) fail('分段方案需要一个分段断路器，单母线不应设置分段断路器。');
  // A left section grows outwards. Leave a full bay between its outer end
  // and the drawing margin even if no spare positions were requested.
  let left=margin(split),count=0;
  return sections.map((section,i)=>{
    const spares=section?.spares??0;
    if (!section?.nodeId || !Array.isArray(section.feeders) || !Number.isInteger(spares) || spares<0)
      fail('请核对各段母线、出线清单和预留间隔数。');
    const columns=Math.max(1,section.feeders.length+spares);
    const width=(columns-1)*standardPitch+2*standardTapInset;
    const right=left+width, growsLeft=split && i===0;
    count+=columns;
    if (count>standardColumnLimit(sections.length)) fail('标准间隔总宽超过 10000，请减少预留列或拆分画面。');
    const first=left+standardTapInset+(growsLeft?spares:0)*standardPitch;
    // Incoming taps fall between feeder lanes, including future spares.
    const supply=columns===1 ? (growsLeft?right-96:left+96) :
      left+standardTapInset+(Math.floor(columns/2)-0.5)*standardPitch;
    const layout={section,left,right,width,first,supply,inner:growsLeft?right:left};
    left=right+tieGap;
    return layout;
  });
}

/** Project just the confirmed bays. Electrical links come from the directory,
 * never from geometry, template order, equipment names or nominal voltage. */
export function standardSymbols(directory,stationId) {
  if (!directory.stations.some(s=>s.stationId===stationId)) fail('请选择当前工程的站点。');
  const invalid=primaryWiringErrors(directory)[0];
  if (invalid) fail(invalid);
  if (!directory.primaryWiring) fail('请先确认标准方案的一次接线。');
  const equipment=new Map(directory.equipment.filter(d=>d.stationId===stationId).map(d=>[d.equipmentId,d]));
  const nodes=new Map(directory.primaryWiring.nodes.filter(n=>n.stationId===stationId).map(n=>[n.nodeId,n]));
  const devices=new Map(directory.primaryWiring.devices.map(d=>[d.equipmentId,d]));
  const elements=[],issues=[],links=[],drawn=new Map(),placed=new Set();

  function label(symbol,name,x,y,width,height,color) {
    const text=primaryCaption(name,width,issues);
    const primaryRef={...symbol.primaryRef,role:symbol.primaryRef.role+'Label',baseText:text};
    symbol.groupId='g-'+symbol.id;
    elements.push(symbol,{...createElement('text',x,y),primaryRef,groupId:symbol.groupId,
      ...(symbol.equipmentId && {equipmentId:symbol.equipmentId}),width,height,text,stroke:color,layer:2});
  }

  function node(nodeId,x,y,bar,{dx=14,dy=-12}={}) {
    const n=nodes.get(nodeId);
    if (!n || n.kind!==(bar?'busbar':'junction')) fail('方案节点 '+(nodeId||'未指定')+' 不属于本站或类型不符。');
    if (drawn.has(nodeId)) fail(n.name+' 在多个位置重复使用，请核对接线方案。');
    const e={...createElement(n.kind),primaryRef:{schemaVersion:1,role:'node',nodeId},
      electrical:{role:'node',terminal:bar?0:1,voltageV:n.voltageV},layer:1,stroke:conductor};
    e.y=y-e.height/2;
    if (bar) {
      Object.assign(e,{x:bar.left,width:bar.width,stroke:busInk,strokeWidth:5});
      // Keep the label at the stationary end, clear of all incoming taps.
      label(e,voltageLabel(n.voltageV)+' · '+n.name,bar.labelX??bar.inner-80,bar.labelY??y-46,160,28,busInk);
    } else {
      e.x=x-e.width/2;
      label(e,n.name,x+dx,y+dy,128,24,'#64748b');
    }
    drawn.set(nodeId,e);
  }

  function device(equipmentId,kind,x,y,from,to,tie=false,third) {
    const owner=equipment.get(equipmentId), spec=devices.get(equipmentId);
    if (!owner || !spec || spec.kind!==kind)
      fail('请核对设备 '+(owner?.name||equipmentId||'未指定')+' 的类型、接线和站点归属。');
    if (placed.has(equipmentId)) fail(owner.name+' 在方案中重复使用。');
    placed.add(equipmentId);
    const ports=[from];
    if (to) ports.push(to);
    if (third) ports.push(third);
    const ordered=ports.map(id=>spec.terminals.find(t=>t.nodeId===id));
    const reversible=['breaker','disconnector','fuse'].includes(kind);
    if (ordered.length!==spec.terminals.length || new Set(ordered).size!==ordered.length ||
        ordered.some((t,i)=>!t || !reversible && t.number!==i+1))
      fail(owner.name+' 的端子接点与方案不一致，请重新核对接线。');
    const e={...createElement(kind),equipmentId,primaryRef:{schemaVersion:1,role:'device'},
      stroke:conductor,layer:1};
    e.x=x-e.width/2;
    e.y=y-e.height/2;
    // T1 normally faces up. At a tie its left-facing rotation is 270°.
    // Turn the symbol, never renumber a terminal or swap the actual nodes.
    e.rotation=((tie?270:0)+(ordered[0].number===1?0:180))%360;
    // PT has an off-centre primary terminal, align it with its fuse.
    if (kind==='voltageTransformer') {
      e.x+=x-anchorPosition(e,{elementId:e.id,terminal:1}).x;
      x=e.x+e.width/2;
    }
    if (tie) label(e,owner.name,x+16,y+34,116,28,'#19344f');
    else label(e,owner.name,x+e.width/2+8,y-14,e.width>=72?100:112,28,'#19344f');
    for (const terminal of ordered) links.push({device:e,terminal});
    return e;
  }

  function feeder(f,x,y,bus,secondBus) {
    const delta=secondBus?standardPitch/2:0;
    device(f.isolatorId,'disconnector',x-delta,y+88,bus,f.middleId);
    if (secondBus) device(f.selectorBId,'disconnector',x+delta,y+88,secondBus,f.middleId);
    node(f.middleId,x,y+166,null,secondBus?{dy:12}:undefined);
    device(f.breakerId,'breaker',x,y+244,f.middleId,f.endId);
    node(f.endId,x,y+320);
    if (f.lineIsolatorId) {
      device(f.lineIsolatorId,'disconnector',x,y+398,f.endId,f.tailId);
      node(f.tailId,x,y+476);
    }
  }

  function finish(lead=primaryLead) {
    const symbols=[...elements];
    for (const {device,terminal} of links)
      elements.push(lead(device,terminal,drawn.get(terminal.nodeId),symbols));
    const bounds=elements.map(elementBounds);
    const width=Math.ceil(Math.max(...bounds.map(b=>b.right))+padding);
    const height=Math.ceil(Math.max(...bounds.map(b=>b.bottom))+padding);
    if (width>10000 || height>10000) fail('标准布局超过 10000 × 10000，请减少间隔或拆分画面。');
    return {elements,width,height,issues};
  }
  return {node,device,feeder,finish};
}

export function layoutStandard(directory,stationId,plan) {
  const {node,device,feeder,finish}=standardSymbols(directory,stationId);
  const sections=sectionsFor(plan);
  for (const bar of sections) {
    const {nodeId,incoming,feeders}=bar.section;
    node(nodeId,bar.left,busY,bar);
    if (incoming) {
      node(incoming.sourceId,bar.supply,busY-188);
      device(incoming.equipmentId,'breaker',bar.supply,busY-108,incoming.sourceId,nodeId);
    }
    feeders.forEach((f,i)=>feeder(f,bar.first+i*standardPitch,busY,nodeId));
  }
  if (plan.tieId) device(plan.tieId,'breaker',sections[0].right+tieGap/2,busY,
    sections[0].section.nodeId,sections[1].section.nodeId,true);
  return finish();
}
