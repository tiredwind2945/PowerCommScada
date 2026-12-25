import {newStableId,validId,validateDirectory} from '../equipment/model.mjs';
import {createScene,createElement,sceneNavigationItems,validateScene} from './model.mjs';
import {elementReferences,ORDINARY_SCREEN_POINTS} from './collector.mjs';
import {elementBounds} from './geometry.mjs';
import {connectPorts} from './wiring.mjs';
import {ports,reciprocal,voltageLabel} from './electrical-model.mjs';
import {primaryIssues} from './primary-references.mjs';
import {compileScheme} from './scheme-compiler.mjs';
import {schemeDevices,schemeNodes,schemeTitles,schemeDrift} from './scheme-versions.mjs';
import {doubleRouter,planSchemeDrawing,schemePointPlan} from './scheme-layout.mjs';
import {standardSymbols,standardPitch as pitch,standardTapInset as inset} from './standard-layout.mjs';
import {parallelBusCrossings} from './scheme-crossings.mjs';

const fail=message=>{throw Error(message);};
const index=(items,key)=>new Map(items.map(item=>[item[key],item]));
const group=(map,key,item)=>{
  if (!map.has(key)) map.set(key,[]);
  map.get(key).push(item);
};
const clip=(text,n)=>text.length>n?text.slice(0,n-1).replace(/[\uD800-\uDBFF]$/,'')+'…':text;
const pageLimit=parallel=>parallel?24:49;
const pin=(e)=>e.kind==='busbar'?0:e.kind==='terminal'?2:1;
const caption=(text,x,y,width,height=28,style={})=>({...createElement('text',x,y),
  width,height,layer:2,text,stroke:'#254768',...style});
const panel=(x,y,width,height,style={})=>({...createElement('rectangle',x,y),
  width,height,fill:'#f3f7fc',stroke:'#d4e1ef',strokeWidth:1,...style});

// Partition the recipe, not its projected coordinates. In particular a full
// station can exceed 10000 px before its individual pages are laid out.
function pagesFor(directory,schemes,maxFeeders) {
  const nodes=index(directory.primaryWiring.nodes,'nodeId');
  const owners=index(directory.equipment,'equipmentId'),areas=index(directory.areas,'areaId');
  function region(bay) {
    const zones=new Set();
    for (const {equipmentId} of bay.devices) {
      let area=areas.get(owners.get(equipmentId).areaId);
      while (area?.type==='bay') area=areas.get(area.parentAreaId);
      if (area) zones.add(area);
    }
    if (zones.size>1) fail(bay.name+' 回设备分属多个分区，请核对目录。');
    return [...zones][0];
  }
  const pages=[];
  if (schemes.length>1) pages.push({kind:'overview',title:'全站总览',label:'全站总览',scheme:null});
  for (const scheme of schemes) {
    const parallel=scheme.templateId==='double';
    const buses=scheme.bays.filter(b=>b.kind==='bus').sort((a,b)=>a.section-b.section);
    const voltages=[...new Set(schemeNodes(scheme).map(n=>nodes.get(n.nodeId).voltageV))]
      .sort((a,b)=>b-a).map(voltageLabel).join(' / ');
    const core=scheme.bays.filter(b=>b.kind!=='feeder').map(b=>b.spares?{...b,spares:0}:b);
    pages.push({scheme,kind:schemes.length===1?'overview':'main',label:schemes.length===1?'全站总览':scheme.name,
      title:scheme.name+' · '+voltages+' · 主接线',projection:{...scheme,bays:core}});
    const size=Math.min(maxFeeders,pageLimit(parallel));
    for (const bus of buses) {
      const zones=new Map();
      for (const bay of scheme.bays) if (bay.kind==='feeder' && bay.section===bus.section)
        group(zones,region(bay),bay);
      const node=nodes.get(bus.nodes.find(n=>n.role==='bus').nodeId),bars=parallel?buses:[bus];
      const first=pages.length;
      for (const [zone,bays] of zones) for (let i=0;i<bays.length;i+=size) {
        const batch=bays.slice(i,i+size);
        const label=(batch.length===1?batch[0].name:batch[0].name+'～'+batch.at(-1).name)+' 回';
        const title=[scheme.name,voltageLabel(node.voltageV),parallel?'双母线':node.name,zone?.name,label].filter(Boolean).join(' · ');
        pages.push({scheme,kind:'feeders',label,title,projection:{...scheme,
          templateId:parallel?'double':'single',bays:[...bars.map(b=>({...b,spares:0})),...batch]}});
      }
      if (pages.length>first) {
        // Spare positions belong to a bus section, not to every fragment.
        // Reserve them once at the outer end, never by inventing bays.
        const last=pages.at(-1);
        const requested=bars.reduce((n,b)=>n+b.spares,0);
        const available=pageLimit(parallel)-(last.projection.bays.length-bars.length);
        last.projection.bays[0].spares=Math.min(requested,available);
        if (requested>available) last.notice='图幅只容纳 '+available+' 个预留列，方案中仍保留 '+requested+' 个。';
      }
    }
  }
  return pages;
}

// Detail pages contain no surrogate incoming breaker or duplicate coupler.
// The only connection to a remote bus will be a reciprocal port pair.
function feederLayout(directory,scheme,plan) {
  const {node,feeder,finish}=standardSymbols(directory,scheme.stationId);
  const {feeders,nodeId}=plan.sections[0],parallel=plan.templateId==='double';
  const lanes=parallel?2:1,left=216,y=parallel?324:148;
  const width=((feeders.length+plan.sections[0].spares)*lanes-1)*pitch+2*inset;
  plan.sections.forEach((s,i)=>node(s.nodeId,left,i?y:148,{left,width,labelX:left-176,labelY:(i?y:148)-14}));
  feeders.forEach((f,i)=>feeder(f,left+inset+pitch*(lanes*i+(parallel ? .5 : 0)),y,nodeId,plan.sections[1]?.nodeId));
  return finish(parallel?doubleRouter(plan):undefined);
}

function drawPage(directory,definition,prefix,screenId,i) {
  const {scheme,kind,title,label,projection}=definition;
  const number=String(i+1).padStart(2,'0');
  const scene=createScene(directory.projectId,screenId,clip(prefix,28)+' '+number+' '+clip(title,94));
  const plan=projection?schemePointPlan(projection):{sections:[]};
  const issues=definition.notice?[definition.notice]:[];
  if (projection) {
    const result=kind==='feeders'?feederLayout(directory,projection,plan):
      planSchemeDrawing(scene,directory,projection);
    scene.elements=(result.scene || result).elements;
    issues.push(...result.issues);
  }
  const connections=scene.elements.filter(e=>e.primaryRef?.role==='device').map(e=>({id:e.equipmentId,elementId:e.id}));
  return {scheme,scene,number,title,label,plan,kind,connections,issues,deviceCount:connections.length,
    nodeCount:scene.elements.filter(e=>e.primaryRef?.role==='node').length,
    connected:scene.elements.filter(e=>e.primaryRef?.role==='lead').length};
}

function pair(links,from,left,to,right,nodeId,voltageV) {
  const assign=(host,peer,target)=>{
    host.linkScreenId=target.scene.screenId;
    host.electrical={role:'port',terminal:pin(host),voltageV,peerId:peer.id};
  };
  assign(left,right,to);
  assign(right,left,from);
  links.push({from:from.scene.screenId,to:to.scene.screenId,nodeId,voltageV,portId:left.id,peerId:right.id});
}

// Allocate a dedicated two-pin terminal for every continuation. T1 is tapped
// into the authoritative bus. T2 goes to exactly one remote primary node.
// Lengthening the bus must preserve the absolute position of existing taps.
function branch(links,{sheet,host},peers) {
  const {scene,plan}=sheet,{nodeId}=host.primaryRef;
  const right=plan.templateId!=='double' && plan.sections[1]?.nodeId===nodeId;
  // The preceding device caption projects beyond the right-hand end.
  const oldX=host.x,oldWidth=host.width,extra=peers.length*pitch+(right?pitch/2:0);
  if (!right) host.x-=extra;
  host.width+=extra;
  const y=host.y+host.height/2;
  for (const e of scene.elements) {
    if (e.primaryRef?.role==='nodeLabel' && e.primaryRef.nodeId===nodeId) {
      e.x=right?host.x+host.width+16:host.x-e.width-16;
      e.y=y-e.height/2;
    }
    if (e.endAnchor?.elementId===host.id)
      e.endAnchor.busRatio=(oldX-host.x+e.endAnchor.busRatio*oldWidth)/host.width;
  }
  for (const [i,peer] of peers.entries()) {
    const x=(right?oldX+oldWidth+pitch/2:host.x)+(i+.5)*pitch;
    const port={...createElement('terminal'),rotation:90,layer:1,stroke:'#175da4'};
    port.x=x-port.width/2;
    port.y=y+58-port.height/2;
    const lead={...createElement('wire'),...connectPorts(host,(x-host.x)/host.width,port,1),stroke:'#345372'};
    const label=caption('→ '+peer.sheet.number+'　'+clip(peer.sheet.label,11),x-76,y+82,152,26,
      {linkScreenId:peer.sheet.scene.screenId,stroke:'#145ca3'});
    scene.elements.push(port,lead,label);
    pair(links,sheet,port,peer.sheet,peer.host,nodeId,host.electrical.voltageV);
    if (peer.sheet.kind==='feeders') {
      const {x,y}=peer.host;
      peer.sheet.scene.elements.push(caption('← '+sheet.number+'　主接线',x-176,y+22,160,24,
        {linkScreenId:scene.screenId,stroke:'#145ca3'}));
    }
  }
}

// A junction shared by three or more schemes needs both an incoming and
// an outgoing port on intermediate pages. Use a short unobstructed stub.
function continuation({sheet:{scene},host}) {
  const x=host.x+host.width/2,y=host.y+host.height/2;
  const elements=scene.elements.filter(e=>e!==host && !(e.kind==='wire' &&
    e.endAnchor?.elementId===host.id && e.points.length===2));
  for (const [dx,dy,rotation] of [[-1,0,180],[1,0,0],[0,-1,270],[0,1,90]]) {
    const port={...createElement('terminal'),rotation,layer:1,stroke:'#175da4'};
    port.x=x+dx*58-port.width/2;
    port.y=y+dy*58-port.height/2;
    const lead={...createElement('wire'),...connectPorts(host,1,port,1),stroke:'#345372'};
    const occupied=[elementBounds(port),elementBounds(lead)];
    if (elements.some(e=>{
      const b=elementBounds(e);
      return occupied.some(a=>a.left<=b.right+3 && b.left<=a.right+3 && a.top<=b.bottom+3 && b.top<=a.bottom+3);
    })) continue;
    const overlap=scene.elements.some(e=>{
      if (e.kind!=='wire' || e.endAnchor?.elementId!==host.id || e.points.length!==2) return false;
      const offset=e.points.at(-1);
      return -offset.x*dx-offset.y*dy>0 && Math.abs(offset.x*dy-offset.y*dx)<1e-6;
    });
    if (overlap) continue;
    scene.elements.push(port,lead);
    return port;
  }
  fail(scene.name+' 的共享接点附近没有跨图端口空间，请调整分区。');
}

function connectPages(sheets) {
  const byNode=new Map(),links=[];
  for (const sheet of sheets) for (const host of sheet.scene.elements)
    if (host.primaryRef?.role==='node') group(byNode,host.primaryRef.nodeId,{sheet,host});
  for (const [nodeId,[root,...peers]] of byNode) {
    if (!peers.length) continue;
    const voltageV=root.host.electrical.voltageV;
    if (peers.some(p=>p.host.kind!==root.host.kind || p.host.electrical.voltageV!==voltageV))
      fail('不同画面上的同一节点类型或电压不一致。');
    if (root.host.kind==='busbar') branch(links,root,peers);
    else for (const [i,peer] of peers.entries()) {
      const previous=i?peers[i-1]:root;
      pair(links,previous.sheet,i?continuation(previous):previous.host,peer.sheet,peer.host,nodeId,voltageV);
    }
  }
  return links;
}

function overview(sheet,sheets) {
  const {scene}=sheet;
  const mains=sheets.filter(s=>s.kind==='main');
  scene.width=1440;
  for (const [i,page] of mains.entries()) {
    const x=40+i%3*460,y=102+Math.floor(i/3)*154;
    const devices=schemeDevices(page.scheme).length,count=page.scheme.bays.filter(b=>b.kind==='feeder').length;
    const style={linkScreenId:page.scene.screenId};
    scene.elements.push(panel(x,y,440,134,style),
      caption(page.number+'　'+clip(page.scheme.name,22),x+14,y+10,412,40,style),
      caption(clip(page.title.slice(page.scheme.name.length+3),40),x+14,y+52,412,26,style),
      caption(schemeTitles[page.scheme.templateId]+'　·　'+count+' 回出线　·　'+devices+' 台设备',x+14,y+88,412,26,
        {...style,stroke:'#175da4'}));
  }
  return Math.max(596,120+Math.ceil(mains.length/3)*154);
}

function arrange(sheet,sheets,prefix) {
  const {scene,kind,scheme}=sheet;
  let footer;
  if (!scheme) footer=overview(sheet,sheets);
  else {
    const bounds=scene.elements.map(elementBounds),left=Math.min(...bounds.map(b=>b.left));
    const top=Math.min(...bounds.map(b=>b.top));
    const width=Math.max(...bounds.map(b=>b.right))-left;
    const height=Math.max(...bounds.map(b=>b.bottom))-top;
    scene.width=Math.max(1200,Math.ceil(width+128));
    const dx=(scene.width-width)/2-left,dy=110-top+Math.max(0,(326-height)/2);
    for (const e of scene.elements) {e.x+=dx;e.y+=dy;}
    // Keep four analog readings below each outlet, away from navigation.
    footer=Math.max(556,Math.ceil(height+110)+(kind==='feeders'?182:120));
  }
  const title=clip(prefix,24)+'　/　'+sheet.number+'　'+clip(sheet.title,46);
  const summary=scheme?sheet.deviceCount+' 台设备　·　'+ports(scene).length+' 个跨图端口':
    sheets.reduce((n,s)=>n+s.deviceCount,0)+' 台设备　·　'+sheets.length+' 张画面';
  scene.elements.push(caption(title,32,22,scene.width-318,42),caption(summary,scene.width-270,28,240));
  const others=sheets.filter(s=>s!==sheet);
  if (!others.length) {
    scene.height=footer;
    return;
  }
  const groupId=newStableId('nav'),columns=Math.floor((scene.width-64)/186);
  scene.navigation={placement:'bottom',groupId};
  for (const [i,page] of others.entries()) {
    const x=32+i%columns*186,y=footer+Math.floor(i/columns)*46;
    const style={groupId,linkScreenId:page.scene.screenId};
    scene.elements.push(panel(x,y,174,36,style),
      caption(page.number+'　'+clip(page.label,13),x+6,y+2,162,32,{...style,stroke:'#175da4'}));
  }
  scene.height=footer+Math.ceil(others.length/columns)*46+18;
}

// Both ends must refer to the same physical node. Merely comparing voltage
// or checking that two screen IDs form a cycle would miss swapped buses.
function portNode(scene,e) {
  if (e.primaryRef?.role==='node') return e.primaryRef.nodeId;
  const tails=scene.elements.filter(w=>w.kind==='wire' && w.endAnchor?.elementId===e.id && w.endAnchor.terminal===1);
  if (e.kind!=='terminal' || e.electrical.terminal!==2 || tails.length!==1) return;
  const host=scene.elements.find(n=>n.id===tails[0].startAnchor?.elementId);
  if (host?.primaryRef?.role==='node' && host.electrical.voltageV===e.electrical.voltageV)
    return host.primaryRef.nodeId;
}

export function validateSplitSheets(sheets) {
  if (!sheets.length || sheets.length>16) fail('一次拆图须为 1～16 张，请增加每图出线回数或减少方案。');
  const pages=index(sheets.map(s=>s.scene),'screenId');
  if (pages.size!==sheets.length) fail('拆图的目标画面重复。');
  const checked=new Set(),members=new Map(),edges=new Map();
  for (const scene of pages.values()) {
    if (scene.projectId!==sheets[0].scene.projectId || scene.collector) fail('整站拆图仅支持同一工程的普通画面。');
    if (ports(scene).length>16) fail(scene.name+' 超过 16 个跨图端口，请增加每图出线回数或调整分区。');
    const error=validateScene(scene)[0];
    if (error) fail(scene.name+' · '+error);
    const navigation=sceneNavigationItems(scene);
    if (navigation.length!==pages.size-1 || navigation.some(n=>!pages.has(n.screenId) || n.screenId===scene.screenId))
      fail(scene.name+' 的站内导航不完整。');
    for (const e of scene.elements) if (e.primaryRef?.role==='node') group(members,e.primaryRef.nodeId,scene.screenId);
    for (const e of ports(scene)) {
      const peer=pages.get(e.linkScreenId),target=peer?.elements.find(t=>t.id===e.electrical.peerId);
      if (!reciprocal(scene,e,peer,target)) fail(scene.name+' 有未互指或电压不一致的跨图端口。');
      const id=portNode(scene,e);
      if (!id || id!==portNode(peer,target)) fail(scene.name+' 的跨图端口没有对应到同一一次节点。');
      if (!edges.has(id)) edges.set(id,new Map());
      group(edges.get(id),scene.screenId,peer.screenId);
    }
  }
  for (const [id,ids] of members) if (ids.length>1) {
    const reachable=new Set([ids[0]]);
    for (const source of reachable) for (const target of edges.get(id)?.get(source) || []) reachable.add(target);
    if (reachable.size!==ids.length) fail('共享节点 '+id+' 缺少跨图接线。');
  }
  // Runtime subscribes to reciprocal peers, never to plain navigation links.
  for (const scene of pages.values()) if (!checked.has(scene.screenId)) {
    const groupIds=new Set([scene.screenId]);
    let count=0;
    for (const id of groupIds) {
      checked.add(id);
      const member=pages.get(id);
      count+=elementReferences(member.elements).length;
      for (const e of ports(member)) groupIds.add(e.linkScreenId);
    }
    if (groupIds.size>9) fail(scene.name+' 互联画面共 '+groupIds.size+' 张，超过 9 张，请增加每图出线回数或调整分区。');
    if (count>ORDINARY_SCREEN_POINTS) fail(scene.name+' 互联画面共 '+count+' 个订阅点，超过 256，请减少显示项。');
  }
  if (new TextEncoder().encode(JSON.stringify([...pages.values()])).length>8*1024*1024)
    fail('拆图结果超过批次 8 MiB，请减少方案或量测。');
}

export function splitStation(directory,schemes,{maxFeeders=6,screenIds=[],prefix=''}={}) {
  if (!Array.isArray(schemes) || !schemes.length) fail('请选择本站接线方案。');
  if (!Number.isInteger(maxFeeders) || maxFeeders<1 || maxFeeders>51) fail('每图出线回数须为 1～51 的整数。');
  const error=validateDirectory(directory)[0];
  if (error) fail(error);
  const station=directory.stations.find(s=>s.stationId===schemes[0].stationId);
  if (!station || !directory.primaryWiring || schemes.some(s=>s.stationId!==station.stationId))
    fail('只可拆分同一站点的已确认接线。');
  const equipment=schemes.flatMap(schemeDevices).map(d=>d.equipmentId);
  if (new Set(equipment).size!==equipment.length || index(schemes,'instanceId').size!==schemes.length)
    fail('拆图方案或设备重复，请核对设备归属。');
  for (const scheme of schemes) {
    const drift=schemeDrift(directory,scheme);
    if (drift.changes.length) fail(scheme.name+' 接线已变化，请先处理方案差异。');
    compileScheme(directory,scheme);
  }
  const definitions=pagesFor(directory,schemes,maxFeeders);
  if (definitions.length>16) fail('拆图预计 '+definitions.length+' 张，超过 16 张，请增加每图出线回数或减少方案。');
  if (typeof prefix!=='string') fail('请填写有效的画面名称前缀。');
  const name=prefix.trim() || station.name;
  if (!Array.isArray(screenIds)) fail('请按图面顺序提供目标画面标识。');
  const ids=definitions.map((_,i)=>screenIds[i]??newStableId('screen'));
  if (ids.some(id=>!validId(id)) || new Set(ids).size!==ids.length) fail('拆图目标画面标识无效或重复。');
  const sheets=definitions.map((definition,i)=>drawPage(directory,definition,name,ids[i],i));
  const links=connectPages(sheets);
  const devices=new Set(equipment),nodes=new Set(schemes.flatMap(schemeNodes).map(n=>n.nodeId));
  const nodeCount=nodes.size;
  let connected=0;
  for (const sheet of sheets) {
    arrange(sheet,sheets,name);
    const {scene,plan}=sheet;
    if (sheet.kind==='feeders' && plan.templateId==='double' &&
        parallelBusCrossings(scene.elements).size!==plan.sections[0].feeders.length)
      fail(scene.name+' 的双母线选择开关跨越位置无法确认。');
    const issue=primaryIssues(scene,directory).find(i=>i.severity==='error' || i.code==='missingLead');
    if (issue) fail(issue.message);
    for (const e of scene.elements) {
      if (e.primaryRef?.role==='device' && !devices.delete(e.equipmentId)) fail('同一设备重复上图。');
      if (e.primaryRef?.role==='node') nodes.delete(e.primaryRef.nodeId);
      if (e.primaryRef?.role==='lead') connected++;
    }
  }
  if (devices.size || nodes.size || connected!==schemes.flatMap(schemeDevices).reduce((sum,d)=>sum+d.terminals.length,0))
    fail('拆图后未完整覆盖方案设备、一次节点和引线。');
  validateSplitSheets(sheets);
  return {sheets,links,deviceCount:equipment.length,nodeCount,connected,
    issues:sheets.flatMap(s=>s.issues.map(message=>s.scene.name+' · '+message))};
}
