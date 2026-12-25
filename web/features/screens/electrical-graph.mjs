import catalog from '../../../contracts/screens/v1/terminals.json' with {type:'json'};
import {validValue, referenceKey} from '../data/model.mjs';
import {discreteMeaning} from './equipment-status.mjs';
import {evaluateDisplayRules} from './display-rules.mjs';
import {twoTerminalSwitches} from './state-config.mjs';
import {reciprocal,sourceTypes} from './electrical-model.mjs';

export const sourceKinds = Object.freeze([...sourceTypes]);
const earthSwitches = ['earthingSwitch','drawiconEarthSwitch'];
export const switchKinds = Object.freeze([...twoTerminalSwitches,'drawiconBusTieSwitch','fuse', ...earthSwitches]);
const conductors = new Set(['wire','terminal','feederLine','tieLine','reactor',
  'drawiconSeriesReactor','drawiconSeriesCapacitor']);
const transformers = new Set(['transformer','threeWindingTransformer','drawiconYY','drawiconYD',
  'drawiconDD','drawiconYYD','drawiconAutotransformer']);
const sourceSymbols = new Set(sourceKinds.filter(k => k !== 'busbar' && k !== 'junction'));
const pins = new Map(Object.entries(catalog.terminals).map(([kind,def]) => [kind,Object.keys(def).map(Number)]));
pins.set('busbar',[0]);
pins.set('wire',[1,2]);
export {earthSwitches,conductors,transformers,sourceSymbols,pins as electricalPins};

// Separate equivalence classes for electrical continuity, possible continuity,
// designed connections and same-voltage sections. No recursion on large loops.
function partition(size) {
  const parent = new Int32Array(size).fill(-1);
  function find(node) {
    let i = node.id;
    while (parent[i] >= 0) {
      if (parent[parent[i]] >= 0) parent[i] = parent[parent[i]];
      i = parent[i];
    }
    return i;
  }
  function join(left,right) {
    let a = find(left), b = find(right);
    if (a === b) return false;
    if (parent[a] > parent[b]) [a,b] = [b,a];
    parent[a] += parent[b];
    parent[b] = a;
    return true;
  }
  return {find,join};
}

function current(record,binding) {
  if (!binding) return;
  const reading = record.readings?.[referenceKey(binding)], state = reading?.state;
  const point = state?.point, q = point?.quality;
  if (reading?.confirmed !== true || state?.availability !== 'current' || q?.validity !== 'good' ||
      q.freshness !== 'fresh' || q.test !== false || q.substituted !== false || !validValue(point.value) ||
      state.projectId !== undefined && state.projectId !== record.scene.projectId ||
      state.configRevision !== undefined && record.revisionId !== undefined && state.configRevision !== record.revisionId ||
      state.nodeId !== undefined && state.nodeId !== binding.nodeId ||
      point.pointId !== undefined && point.pointId !== binding.pointId) return;
  return reading;
}

function contact(record) {
  const e = record.element, b = e.binding;
  if (record.override !== undefined) return ['on','off'].includes(record.override) ? record.override : 'unknown';
  const reading = current(record,b);
  if (!reading) return 'unknown';
  if (e.electrical?.role === 'source') {
    // Use exactly the same raw decimal/64-bit comparison as display conditions.
    if (b.property !== 'value' || !Number.isFinite(e.electrical.threshold)) return 'unknown';
    const condition = {source:'primary',op:'gt',value:String(e.electrical.threshold)};
    const rule = {match:'all',effect:'highlight',conditions:[condition]};
    const display = evaluateDisplayRules({binding:b,displayRules:[rule]},null,record.readings);
    return display.unknown ? 'unknown' : display.highlight ? 'on' : 'off';
  }
  if (e.bindingSlot && !b.states?.length) return 'unknown';
  const value = reading.state.point.value;
  const key = value.kind === 'enumeration' ? value.code : String(value.value);
  const mappings = b.states?.filter(s => s.value === key ||
    value.kind === 'singlePoint' && s.value === String(Number(value.value))) || [];
  if (mappings.length > 1 || b.states?.some(s => s.meaning) && !mappings[0]?.meaning) return 'unknown';
  const meaning = discreteMeaning(b,reading);
  if (meaning === 'open') return 'off';
  if (meaning !== 'closed' && !(earthSwitches.includes(e.kind) && meaning === 'earthed')) return 'unknown';
  const rack = e.statusBindings?.racking;
  if (rack && discreteMeaning(rack,current(record,rack),'racking') !== 'rackedIn') return 'unknown';
  return 'on';
}

function portPair(record,byScreen) {
  const {element:e,scene} = record;
  const peer = byScreen.get(e.linkScreenId)?.get(e.electrical.peerId);
  if (!peer || !reciprocal(scene,e,peer.scene,peer.element)) return;
  return peer.nodes.find(n => n.number === peer.element.electrical.terminal);
}

// Only decoded, authorized documents from the root revision are eligible.
// A missing peer contributes uncertainty, never an assumed open circuit.
export function analyzeTopology(documents, {readings=new Map(),simulation=new Map()}={}) {
  const root = documents[0], records = [], byScreen = new Map(), screens = new Map();
  const issues = [], counts = {live:0,dead:0,unknown:0,mixed:0};
  const issue = (record,code,message) => issues.push({screenId:record.scene.screenId,elementId:record.element.id,code,message});
  let size = 0;
  for (const {scene,revisionId,revisionRowVersion} of documents) {
    if (scene.projectId !== root.scene.projectId || revisionId !== root.revisionId ||
        revisionRowVersion !== root.revisionRowVersion || scene.collector || byScreen.has(scene.screenId)) continue;
    const index = new Map();
    byScreen.set(scene.screenId,index);
    screens.set(scene.screenId,new Map());
    for (const element of scene.elements) {
      const numbers = pins.get(element.kind);
      if (!numbers) continue;
      const nodes = numbers.map(number => ({id:size++,number,links:0}));
      const record = {scene,element,nodes,revisionId,readings:readings.get(scene.screenId),
        override:simulation.get(scene.screenId)?.get(element.id)};
      records.push(record);
      index.set(element.id,record);
    }
  }

  const closed = partition(size), possible = partition(size), design = partition(size), voltage = partition(size);
  const sources = [], missing = [], grounds = [], declared = [], contacts = [], wires = [];
  function connect(a,b,mode='on',transfer=false) {
    design.join(a,b);
    if (mode === 'off') return;
    possible.join(a,b);
    if (mode !== 'on') return;
    if (!transfer) voltage.join(a,b);
    return closed.join(a,b);
  }

  for (const r of records) {
    const {element:e,nodes} = r, electrical = e.electrical;
    if (conductors.has(e.kind) || transformers.has(e.kind)) {
      for (const n of nodes.slice(1)) connect(nodes[0],n,'on',transformers.has(e.kind));
    } else if (e.kind === 'currentTransformer') {
      // The measurement secondary must never bridge the primary circuit.
      connect(nodes[0],nodes[1]);
    } else if (switchKinds.includes(e.kind)) {
      r.contact = contact(r);
      if (r.contact === 'unknown') issue(r,'unknown-switch','开关位置未确认，按可能导通分析。');
      if (earthSwitches.includes(e.kind)) {
        if (r.contact !== 'off') grounds.push({r,node:nodes[0],mode:r.contact});
      } else contacts.push(r);
    } else if (e.kind === 'ground') grounds.push({r,node:nodes[0],mode:'on'});

    if (e.kind === 'wire') wires.push(r);
    if (electrical) {
      const node = nodes.find(n => n.number === electrical.terminal);
      if (!node) continue;
      declared.push({r,node,voltageV:electrical.voltageV});
      if (electrical.role === 'source') {
        r.contact = contact(r);
        sources.push({r,node});
        if (r.contact === 'unknown') issue(r,'unknown-source','电源测量未确认，无法确定供电状态。');
      } else if (electrical.role === 'port') {
        const peer = portPair(r,byScreen);
        if (!peer) {
          missing.push(node);
          issue(r,'missing-peer','跨图对端不可用、未互指或额定电压不一致。');
        } else {
          node.links++;
          if (node.id < peer.id) connect(node,peer);
        }
      }
    }
  }

  // Index all internal and cross-screen links before attaching wires. Whether
  // a wire closes a loop must not depend on the stacking order of its devices.
  for (const r of wires) {
    const {element:e,nodes,scene} = r;
    for (const [i,anchor] of [e.startAnchor,e.endAnchor].entries()) {
      const target = byScreen.get(scene.screenId).get(anchor?.elementId);
      const bus = target?.element.kind === 'busbar';
      const pin = bus ? 0 : anchor?.terminal;
      const node = target?.nodes.find(n => n.number === pin);
      if (!node || target.element.kind === 'wire' || Object.keys(anchor).length !== 2 ||
          bus && !(Number.isFinite(anchor.busRatio) && anchor.busRatio >= 0 && anchor.busRatio <= 1)) {
        issue(r,'loose-wire',(i ? '终点' : '起点')+'未关联有效电气端子。');
        missing.push(nodes[i]);
        continue;
      }
      node.links++;
      if (!connect(nodes[i],node)) issue(r,'loop','导线形成闭环或重复短接，请核对接点。');
    }
  }

  // Test bypasses before closing any switches so a second parallel switch
  // is not mistaken for a permanent short across the first one.
  for (const r of contacts) {
    const [a,b] = r.nodes;
    if (voltage.find(a) === voltage.find(b)) issue(r,'bypass','开关两端被固定导体短接。');
  }
  for (const r of contacts) {
    const [a,b] = r.nodes;
    if (connect(a,b,r.contact) === false) issue(r,'loop','合位开关形成供电环路。');
  }

  const active = new Map(), uncertain = new Set(), configured = new Set(), confirmed = new Set(), rated = new Map();
  for (const {r,node} of sources) {
    configured.add(design.find(node));
    if (r.contact !== 'unknown') confirmed.add(design.find(node));
    if (r.contact === 'off') continue;
    uncertain.add(possible.find(node));
    if (r.contact !== 'on') continue;
    const id = closed.find(node);
    if (!active.has(id)) active.set(id,[]);
    const list = active.get(id);
    if (list.length === 1) issue(r,'parallel-sources','同一导通网络有多个带电电源，请核对并列运行方式。');
    // Bound the per-node explanation for large simulated networks.
    if (list.length < 8) list.push(r.scene.name+' · '+(r.element.text || r.element.binding?.pointId || r.element.id));
  }
  for (const {r,node,voltageV} of declared) {
    const id = voltage.find(node), prior = rated.get(id);
    if (prior && prior.voltageV !== voltageV) {
      issue(r,'voltage-conflict','同一导电区额定电压冲突（'+prior.voltageV+' V 和 '+voltageV+' V）。');
      missing.push(node);
    } else rated.set(id,{voltageV});
  }
  for (const node of missing) uncertain.add(possible.find(node));

  const isolated = new Set();
  for (const r of records) {
    const {element:e,nodes} = r;
    // A source injects at the explicitly chosen pin only. Spare poles, instrument
    // windings and generic diagram symbols do not imply internal continuity.
    if (sourceSymbols.has(e.kind)) {
      const unknown = nodes.filter(n => n.links && n.number !== e.electrical?.terminal);
      for (const node of unknown) uncertain.add(possible.find(node));
      if (unknown.length) issue(r,'unconfigured-source','接入的电源端子未指定供电测量。');
    }
    if (e.kind === 'wire') continue;
    const spare = nodes.filter(n => !n.links && (nodes.length === 1 || switchKinds.includes(e.kind) ||
      e.kind === 'terminal' || transformers.has(e.kind) || n.number === e.electrical?.terminal));
    if (spare.length) issue(r,'loose-terminal','未接线端子 '+spare.map(n => 'T'+n.number).join('、')+'。');
    const earth = e.statusBindings?.earthing;
    if (earth) {
      const m = discreteMeaning(earth,current(r,earth),'earthing');
      if (m !== 'open') for (const node of nodes) grounds.push({r,node,mode:m === 'earthed' ? 'on' : 'unknown'});
    }
    for (const node of nodes) {
      if (!node.links && node.number !== e.electrical?.terminal && !switchKinds.includes(e.kind)) continue;
      const id = design.find(node);
      if (!configured.has(id) && !isolated.has(id)) {
        isolated.add(id);
        issue(r,'island','该电气网络没有已配置的电源，状态未知。');
      }
    }
  }
  for (const {r,node,mode} of grounds) {
    if (mode === 'on' && active.has(closed.find(node))) issue(r,'live-ground','接地端与带电电源导通，请核查。');
    else if (uncertain.has(possible.find(node))) issue(r,'possible-ground','存在可能的带电接地路径，需核查。');
  }

  const empty = [];
  for (const {element:e,nodes,scene,contact} of records) {
    const terminals = nodes.map(node => {
      const live = active.get(closed.find(node));
      const state = live ? 'live' : !confirmed.has(design.find(node)) || uncertain.has(possible.find(node)) ? 'unknown' : 'dead';
      return {number:node.number,state,sources:live || empty};
    });
    const used = terminals.filter((t,i) => nodes[i].links || t.number === e.electrical?.terminal ||
      e.kind === 'wire' || switchKinds.includes(e.kind));
    const values = used.length ? used : terminals;
    const state = values.every(t => t.state === values[0].state) ? values[0].state : 'mixed';
    const labels = values.length === 1 ? values[0].sources : [...new Set(values.flatMap(t => t.sources))].slice(0,8);
    screens.get(scene.screenId).set(e.id,{state,terminals,sources:labels,...(contact && {contact})});
    counts[state]++;
  }
  return {screens,issues,counts,islands:isolated.size};
}
