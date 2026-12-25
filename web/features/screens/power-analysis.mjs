// Local reachability only. No commands or persistence.
import {voltageLabel} from './electrical-model.mjs';

const stateOf=value=>value==='on' || value==='off'?value:'unknown';
const definite=edge=>edge.mode==='on';
const available=edge=>edge.mode!=='off';
export const adjustable=item=>item.sourcePin!==undefined || item.contact || item.earthSwitch;

// A terminal belongs to a design network, a conducting section and a
// larger section including uncertain contacts.
function partition(pins,accept) {
  const group=new Map(),groups=[];
  for (const start of pins) {
    if (group.has(start)) continue;
    const area={pins:[start],sources:[],edges:0};
    group.set(start,area);
    groups.push(area);
    for (const pin of area.pins) {
      if (pin.source) area.sources.push(pin);
      for (const edge of pin.edges) {
        if (!accept(edge)) continue;
        area.edges++;
        if (group.has(edge.to)) continue;
        group.set(edge.to,area);
        area.pins.push(edge.to);
      }
    }
  }
  return {group,groups};
}

function makeGraph(network,states) {
  const entries=new Map(),pins=[];
  function link(a,b,mode,kind) {
    if (!a || !b) throw Error('电气分析发现无法解析的端子引用。');
    a.edges.push({to:b,mode,kind});
    b.edges.push({to:a,mode,kind});
    if (kind==='external') {a.linked=true;b.linked=true;}
  }
  for (const item of network.items) {
    const contact=adjustable(item)?stateOf(states.get(item.key)):undefined;
    const terminals=item.pins.map(pin=>({item,pin,edges:[],source:pin===item.sourcePin?contact:undefined,
      uncertain:item.uncertainPins?.includes(pin),voltageV:pin===item.ratedPin?item.voltageV:undefined}));
    entries.set(item.key,{item,contact,terminals});
    pins.push(...terminals);
    if (item.contact) link(terminals[0],terminals[1],contact,'contact');
    if (item.transfer || item.conductor) {
      const count=item.kind==='currentTransformer'?Math.min(2,terminals.length):terminals.length;
      for (let i=1;i<count;i++) link(terminals[0],terminals[i],'on',item.transfer?'transfer':'fixed');
    }
  }
  const terminal=(key,n)=>entries.get(key)?.terminals.find(t=>t.pin===n);
  for (const edge of network.links)
    link(terminal(edge.a,edge.ap),terminal(edge.b,edge.bp),'on','external');
  return {entries,pins,terminal};
}

// A winding has an independent supply only if a source still reaches it with
// THIS transformer removed. Represent transformers as hubs, with a virtual
// root for sources. One iterative low-link traversal tests all cuts in rings.
function independentFeeds(transformers,zones,possible) {
  const vertex=()=>({neighbors:new Set(),children:[]});
  const root=vertex(),hubs=new Map(),blocks=new Map();
  function join(a,b) {a.neighbors.add(b);b.neighbors.add(a);}
  for (const entry of transformers) {
    const hub=vertex();
    hubs.set(entry,hub);
    for (const pin of entry.terminals) {
      const zone=zones.group.get(pin);
      if (!blocks.has(zone)) {
        const node=vertex();
        blocks.set(zone,node);
        if (zone.sources.some(s=>s.source==='on' || possible && s.source==='unknown')) join(root,node);
      }
      join(hub,blocks.get(zone));
    }
  }
  let serial=0;
  const stack=[];
  function enter(v,parent) {
    v.parent=parent;
    v.low=v.start=++serial;
    v.next=v.neighbors.values();
    stack.push(v);
    parent?.children.push(v);
  }
  enter(root);
  while (stack.length) {
    const v=stack.at(-1),n=v.next.next().value;
    if (!n) {
      stack.pop();
      v.end=serial;
      if (v.parent) v.parent.low=Math.min(v.parent.low,v.low);
    } else if (!n.start) enter(n,v);
    else if (n!==v.parent) v.low=Math.min(v.low,n.start);
  }
  return (entry,pin)=>{
    const hub=hubs.get(entry),node=blocks.get(zones.group.get(pin));
    if (!node.start) return false;
    if (node.start<hub.start) return true;
    const child=hub.children.find(c=>c.start<=node.start && node.start<=c.end);
    return child?.low<hub.start;
  };
}

function transformerRisks(transformers,voltage,possibleVoltage,emit,issue) {
  if (!transformers.length) return;
  const certain=independentFeeds(transformers,voltage,false);
  const possible=independentFeeds(transformers,possibleVoltage,true);
  for (const entry of transformers) {
    const ranks=entry.terminals.map(t=>voltage.group.get(t).rating);
    if (ranks.some(v=>!v)) {
      issue(entry.terminals[0],'winding-rating','绕组额定电压信息不全，未推断反送方向。');
      continue;
    }
    for (let i=0;i<ranks.length;i++) {
      const high=entry.terminals[i];
      if (certain(entry,high)) continue;
      const incoming=entry.terminals.filter((t,j)=>ranks[j]<ranks[i] && possible(entry,t));
      if (!incoming.length) continue;
      const low=incoming.find(t=>certain(entry,t))||incoming[0];
      const uncertain=!certain(entry,low) || possible(entry,high) || high.incomplete || low.incomplete;
      emit(high,'reverse-winding',uncertain,
        'T'+low.pin+'（'+voltageLabel(voltage.group.get(low).rating)+'）可经变压器反送至 T'+high.pin+'（'+voltageLabel(ranks[i])+'）。',
        {via:low.pin});
    }
  }
}

function inspectVoltage(voltage,possibleVoltage,issue) {
  for (const zone of voltage.groups) {
    const ratings=new Set(zone.pins.map(t=>t.voltageV).filter(Boolean));
    if (ratings.size===1) zone.rating=[...ratings][0];
    if (ratings.size<2) continue;
    issue(zone.pins.find(t=>t.voltageV),'voltage-conflict','导通区存在不同额定电压（'+[...ratings].slice(0,5).map(voltageLabel).join('、')+'）。','error');
    for (const t of zone.pins) t.uncertain=true;
  }
  for (const zone of possibleVoltage.groups) {
    const ratings=new Set(zone.pins.map(t=>voltage.group.get(t).rating).filter(Boolean));
    if (ratings.size>1) issue(zone.pins.find(t=>t.voltageV),'possible-voltage','未知开关可能连通不同额定电压的区段。');
  }
}

function inspectComponents({groups},design,possible,issue) {
  const islands=[],supplied=[];
  for (const zone of groups) {
    const used=zone.pins.filter(t=>t.linked || t.source || t.item.kind==='wire' || t.item.nodeId);
    if (!used.length) continue;
    const head=used.find(t=>t.item.kind==='busbar') || used.find(t=>t.item.kind!=='wire') || used[0];
    const live=zone.sources.filter(t=>t.source==='on');
    if (zone.edges/2>=zone.pins.length)
      issue(head,'loop','存在导通环路，请核对是否为设计的环网或重复接线。');
    if (live.length>1) issue(live[0],'parallel-sources','同一导通区域有 '+live.length+' 个供电电源。');
    const reach=possible.group.get(head);
    const type=reach.power?'possible':reach.incomplete?'incomplete':
      !design.group.get(head).known?'unconfigured':'dead';
    const reason={possible:'存在未确认的供电路径',incomplete:'接线或电源资料不全',
      unconfigured:design.group.get(head).sources.length?'设计网络无已确认电源':'设计网络无已配置电源',dead:'当前无可达供电电源'}[type];
    const items=[...new Set(used.map(t=>t.item))];
    const boundary=new Set();
    for (const t of zone.pins) if (t.edges.some(edge=>edge.mode!=='on')) boundary.add(t.item);
    if (live.length) {
      // Compare within one designed network. Separate drawings alone do not
      // make a split supply, and an unknown tie cannot prove separation.
      const split=design.group.get(head).energized>live.length;
      const separation=!split?null:reach.incomplete || reach.energized>live.length?'unknown':'split';
      const prefix=separation==='split'?'分列供电':separation?'分列状态待核实':'供电来源';
      supplied.push({head,items,members:zone.pins,boundary:[...boundary],type:'supplied',separation,
        reason:prefix+'　'+live.map(t=>t.item.label).join('、')});
      continue;
    }
    islands.push({head,items,members:zone.pins,boundary:[...boundary],type,reason});
    if (type==='unconfigured') issue(head,'no-supply',reason+'，无法推定失电。');
  }
  return {islands,supplied};
}

export function analyzePower(network,states=new Map()) {
  const graph=makeGraph(network,states);
  const {pins,entries}=graph;
  const design=partition(pins,()=>true);
  const closed=partition(pins,definite),possible=partition(pins,available);
  const voltage=partition(pins,e=>e.kind!=='transfer' && definite(e));
  const possibleVoltage=partition(pins,e=>e.kind!=='transfer' && available(e));
  const fixed=partition(pins,e=>e.kind==='external' || e.kind==='fixed');
  const issues=[...network.issues],backfeeds=[],screens=new Map(),transformers=[];
  const counts={live:0,dead:0,unknown:0,mixed:0};
  function issue(t,code,message,severity='warning') {
    issues.push({key:t.item.key,pin:t.pin,...t.item.locations[0],stationId:t.item.stationId,code,message,severity});
  }
  function feed(t,code,possible,message,details) {
    backfeeds.push({key:t.item.key,pin:t.pin,code,possible,message,...details});
    issue(t,code,message);
  }
  inspectVoltage(voltage,possibleVoltage,issue);
  for (const area of design.groups) {
    area.known=area.sources.some(t=>t.source!=='unknown');
    area.energized=area.sources.filter(t=>t.source==='on').length;
  }
  for (const area of closed.groups) area.power=area.sources.some(t=>t.source==='on');
  for (const area of possible.groups) {
    area.incomplete=area.pins.some(t=>t.uncertain);
    area.energized=area.sources.filter(t=>t.source==='on').length;
    area.power=area.sources.filter(t=>t.source!=='off').length;
  }
  for (const t of pins) {
    const zone=possible.group.get(t);
    t.incomplete=zone.incomplete;
    t.state=closed.group.get(t).power?'live':
      zone.power || zone.incomplete || !design.group.get(t).known?'unknown':'dead';
    if (t.source && t.source!=='on' && zone.power>(t.source==='unknown'?1:0)) {
      const risk=t.state!=='live' || t.source!=='off' || t.incomplete;
      feed(t,'reverse-source',risk,t.source==='off'?'停供电源端存在从其他电源反送的路径。':'电源状态未确认，存在其他电源反送的可能。');
    }
  }
  for (const entry of entries.values()) {
    const {item,contact,terminals}=entry,[first,last]=terminals;
    if (contact==='unknown') issue(first,item.sourcePin!==undefined?'unknown-source':'unknown-switch',
      item.sourcePin!==undefined?'未确认电源是否供电。':'开关位置未知，按可能导通分析。');
    if (item.transfer) transformers.push(entry);
    if (item.contact) {
      if (fixed.group.get(first)===fixed.group.get(last))
        issue(first,'bypass','开关两端被固定导体短接。','error');
      else if (contact==='off' && first.state==='live' && last.state==='live') {
        // Both sides being live is not evidence of current through an open contact.
        issue(first,'both-live','分位开关两端均有供电路径，分位未切除两侧电源。');
      }
      const a=voltage.group.get(first).rating,b=voltage.group.get(last).rating;
      if (contact==='off' && a && b && a!==b)
        issue(first,'open-voltage','开关两侧额定电压不同（'+voltageLabel(a)+' 和 '+voltageLabel(b)+'）。','error');
    }
    if (item.ground || item.earthSwitch && contact!=='off') {
      if (first.state==='live' && contact!=='unknown') issue(first,'live-ground','接地端与供电电源导通。','error');
      else if (first.state!=='dead') issue(first,'possible-ground','接地处供电路径或接地开关位置不确定。');
    }
    const connected=terminals.filter(t=>t.linked || t.source || item.contact || item.kind==='wire');
    const used=connected.length?connected:terminals;
    entry.state=used.every(t=>t.state===used[0].state)?used[0].state:'mixed';
    counts[entry.state]++;
    const view={state:entry.state,contact,terminals:terminals.map(t=>({number:t.pin,state:t.state}))};
    for (const {screenId,elementId} of item.locations) {
      if (!screens.has(screenId)) screens.set(screenId,new Map());
      screens.get(screenId).set(elementId,view);
    }
  }
  transformerRisks(transformers,voltage,possibleVoltage,feed,issue);
  const {islands,supplied}=inspectComponents(closed,design,possible,issue);
  issues.sort((a,b)=>Number(b.severity==='error')-Number(a.severity==='error'));
  return {...graph,islands,supplied,backfeeds,issues,counts,screens};
}

// One shortest terminal path per reachable source. Search definite routes
// first, so a shorter path across an unknown breaker cannot mask a known one.
export function traceSupply(report,key,pin,reverse=null) {
  const target=report.terminal(key,pin);
  const paths=[],seen=new Set();
  if (!target) return {paths,total:0};
  // A reverse path must originate elsewhere and enter the specified
  // transformer from the lower-rated winding, never through a sibling leg.
  const via=reverse?.via===undefined?null:report.terminal(key,reverse.via);
  for (const possible of [false,true]) {
    const queue=[via||target],parent=new Map([[target,null]]);
    if (via) parent.set(via,target);
    for (const t of queue) {
      if ((t.source==='on' || possible && t.source==='unknown') && !seen.has(t) && !(reverse && t===target)) {
        seen.add(t);
        if (paths.length<16) {
          const steps=[];
          for (let p=t;p;p=parent.get(p)) {
            const last=steps.at(-1);
            if (last?.item===p.item) last.exit=p.pin;
            else steps.push({item:p.item,pin:p.pin});
          }
          paths.push({source:t.item,possible:possible || !!reverse?.possible,steps});
        }
      }
      for (const edge of t.edges) {
        if (parent.has(edge.to) || !(possible?available:definite)(edge) ||
            via && edge.to.item===target.item) continue;
        parent.set(edge.to,t);
        queue.push(edge.to);
      }
    }
  }
  return {paths,total:seen.size};
}

// A breaker losing supply on just one terminal must not be counted as an
// entire device outage. Compare per terminal on the same immutable network.
export function compareSupply(before,after) {
  const changes=[],counts={lost:0,partial:0,restored:0,uncertain:0,resolved:0};
  if (before.entries.size!==after.entries.size) throw Error('基准和模拟必须使用同一接线快照。');
  for (const {item,terminals} of before.entries.values()) {
    const current=after.entries.get(item.key);
    if (current?.item!==item) throw Error('基准和模拟必须使用同一接线快照。');
    if (item.kind==='wire') continue;
    const pins=[];
    terminals.forEach((t,i)=>{
      const next=current.terminals[i].state;
      if (t.state!==next && (t.linked || t.source || item.contact))
        pins.push({pin:t.pin,before:t.state,after:next});
    });
    if (!pins.length) continue;
    const lost=pins.some(p=>p.before==='live' && p.after==='dead');
    const type=lost ? current.state==='dead'?'lost':'partial':
      pins.some(p=>p.after==='unknown')?'uncertain':
      pins.some(p=>p.before==='dead' && p.after==='live')?'restored':'resolved';
    counts[type]++;
    changes.push({item,type,pins});
  }
  return {changes,counts};
}
