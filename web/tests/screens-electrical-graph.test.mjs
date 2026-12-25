import test from 'node:test';
import assert from 'node:assert/strict';
import {createElement,createScene} from '../features/screens/model.mjs';
import {connectPorts} from '../features/screens/wiring.mjs';
import {analyzeTopology,sourceKinds,switchKinds} from '../features/screens/electrical-graph.mjs';
import {referenceKey} from '../features/data/model.mjs';

const binding = (pointId, property='state', states=[]) => ({pointId,nodeId:'n',property,states,unit:'',decimals:0});
const element = (kind,id,y,props={}) => ({...createElement(kind,100,y),id,...props});
const supply = (id,y,terminal=1,kind='generator') => element(kind,id,y,{text:'电源 '+id,
  electrical:{role:'source',terminal,threshold:5,voltageV:10000},binding:binding(id,'value')});
const wire = (id,a,pinA,b,pinB) => ({...element('wire',id,0),...connectPorts(a,pinA,b,pinB)});
const doc = (screenId,...elements) => ({scene:{...createScene('p',screenId,'站 '+screenId),elements},
  revisionId:'v',revisionRowVersion:'3',rowVersion:'1'});
const state = (result,id,key='main') => result.screens.get(key).get(id);
const code = (result,key,id) => result.issues.some(i => i.code === key && (!id || i.elementId === id));
const sample = (value,quality={}) => ({confirmed:true,state:{projectId:'p',configRevision:'v',nodeId:'n',availability:'current',
  point:{value,quality:{validity:'good',freshness:'fresh',test:false,substituted:false,...quality}}}});
const numeric = value => sample({kind:'float64',value});
const position = value => sample({kind:'singlePoint',value});
const inputs = (entries, key='main') => ({readings:new Map([[key,
  Object.fromEntries(Object.entries(entries).map(([id,v]) => [referenceKey(binding(id)),v]))]])});
const preview = entries => ({simulation:new Map(Object.entries(entries).map(([id,v]) => [id,new Map(Object.entries(v))]))});

function feeder(kind='breaker', top=1) {
  const source = supply('gen',10), contact = element(kind,'qf',190,{binding:binding('qf')});
  const bus = element('busbar','bus',340,{electrical:{role:'node',terminal:0,voltageV:10000}});
  const motor = element('motor','m',460);
  const d = doc('main',source,contact,bus,motor,wire('a',source,1,contact,top),
    wire('b',contact,top+1,bus,.25),wire('c',bus,.6,motor,1));
  return {d,source,contact,bus,motor};
}

test('simulation follows explicit wire endpoints, separate bus taps and switch poles, without changing the scene', () => {
  const {d} = feeder(), before = structuredClone(d);
  assert.ok(sourceKinds.includes('busbar') && switchKinds.includes('drawiconBusTieSwitch'));
  const run = qf => analyzeTopology([d],preview({main:{gen:'on',qf}}));
  const closed = run('on');
  assert.equal(closed.islands,0);
  assert.deepEqual(closed.counts,{live:7,unknown:0,dead:0,mixed:0});
  assert.deepEqual(state(closed,'m').sources,['站 main · 电源 gen']);
  assert.deepEqual(state(closed,'bus').terminals.map(n => n.number),[0]);
  const open = run('off');
  assert.equal(state(open,'a').state,'live');
  assert.equal(state(open,'qf').state,'mixed');
  assert.deepEqual(state(open,'qf').terminals.map(n => n.state),['live','dead']);
  assert.equal(state(open,'m').state,'dead');
  const unknown = run('unknown');
  assert.equal(state(unknown,'qf').contact,'unknown');
  assert.equal(state(unknown,'m').state,'unknown');
  assert.ok(code(unknown,'unknown-switch'));
  assert.deepEqual(d,before);
  assert.equal(analyzeTopology([d]).counts.unknown,7);
});

test('measured voltage compares unrounded samples; synchronized numeric values alone can inject power', () => {
  const {d} = feeder();
  const run = gen => analyzeTopology([d],inputs({gen,qf:position(true)}));
  for (const value of [numeric(6),sample({kind:'uint64',value:'6'}),sample({kind:'int64',value:'6'}),
    sample({kind:'decimal',coefficient:'5000000000000000001',scale:18})]) assert.equal(state(run(value),'m').state,'live');
  for (const value of [numeric(5),sample({kind:'decimal',coefficient:'4999999999999999999',scale:18})])
    assert.equal(state(run(value),'m').state,'dead');
  for (const value of [position(true),sample({kind:'text',value:'12'}),numeric(Infinity),undefined]) {
    const result = run(value);
    assert.equal(state(result,'m').state,'unknown');
    assert.ok(code(result,'unknown-source','gen'));
  }
});

test('quality, identity and revision failures never become an inferred open switch or a confirmed source', () => {
  const {d} = feeder();
  for (const alter of [
    r => r.confirmed = false, r => r.state.availability = 'stale',
    r => r.state.point.quality.freshness = 'stale', r => r.state.point.quality.test = true,
    r => r.state.point.quality.substituted = true, r => r.state.point.quality.validity = 'suspect',
    r => r.state.point.quality.validity = 'bad',r => r.state.projectId = 'other',r => r.state.configRevision = 'old',
    r => r.state.nodeId = 'other',r => r.state.point.pointId = 'other'
  ]) for (const id of ['gen','qf']) {
    const signals = {gen:numeric(12),qf:position(true)};
    alter(signals[id]);
    const result = analyzeTopology([d],inputs(signals));
    assert.equal(state(result,'m').state,'unknown');
    assert.equal(state(result,id).contact,'unknown');
  }
});

test('configured polarity wins over native single/double points, while contradictory double states and unmapped enums stay unknown', () => {
  const {d,contact} = feeder('drawiconBusTieSwitch',0);
  const run = qf => state(analyzeTopology([d],inputs({gen:numeric(11),qf})), 'm').state;
  const dp = value => sample({kind:'doublePoint',value});
  assert.equal(run(dp('on')),'live');
  assert.equal(run(dp('off')),'dead');
  contact.binding.states=[{value:'1',meaning:'open'},{value:'0',meaning:'closed'},
    {value:'indeterminate',meaning:'closed'},{value:'intermediate',meaning:'open'},
    {value:'E',meaning:'closed'},{value:'on',meaning:'open'}];
  assert.equal(run(position(true)),'dead');
  assert.equal(run(position(false)),'live');
  assert.equal(run(dp('on')),'dead');
  assert.equal(run(dp('off')),'unknown');
  for (const value of ['intermediate','indeterminate']) assert.equal(run(dp(value)),'unknown');
  assert.equal(run(sample({kind:'enumeration',code:'E'})),'live');
  assert.equal(run(sample({kind:'enumeration',code:'1'})),'dead');
  assert.equal(run(sample({kind:'enumeration',code:'O'})),'unknown');
  contact.binding.states.push({value:'true',meaning:'closed'});
  assert.equal(run(position(true)),'unknown');
  contact.binding.states=[];
  contact.bindingSlot={key:'position'};
  assert.equal(run(position(true)),'unknown');
  delete contact.binding;
  assert.equal(run(position(true)),'unknown');
});

test('drawout contacts require working-position evidence before conducting', () => {
  const {d,contact} = feeder('drawiconTruckSwitch',0);
  contact.statusBindings={racking:binding('rack','state',[{value:'1',meaning:'rackedIn'},{value:'0',meaning:'rackedOut'}])};
  const run = rack => state(analyzeTopology([d],inputs({gen:numeric(12),qf:position(true),rack})),'m').state;
  assert.equal(run(position(true)),'live');
  assert.equal(run(position(false)),'unknown');
  assert.equal(run(undefined),'unknown');
});

test('dangling or coincident drawings are not connected, even at the same coordinates', () => {
  const {d,source,bus} = feeder();
  const plain = d.scene.elements.find(e => e.id === 'a');
  delete plain.endAnchor;
  const testData = preview({main:{gen:'on',qf:'on'}});
  let result = analyzeTopology([d],testData);
  assert.equal(state(result,'a').state,'live');
  assert.equal(state(result,'m').state,'unknown');
  assert.ok(code(result,'loose-wire','a') && code(result,'loose-terminal','qf'));
  assert.ok(code(result,'island') && result.islands === 1);
  delete source.electrical;
  delete bus.electrical;
  result = analyzeTopology([d],testData);
  assert.equal(result.counts.live,0);
  assert.equal(result.counts.dead,0);
  assert.ok(code(result,'unconfigured-source','gen'));
});

test('transformers transfer power without equating voltage sections, CT secondaries are not primary jumpers', () => {
  const {d,bus} = feeder('transformer');
  bus.electrical.voltageV=400;
  const sim = preview({main:{gen:'on'}});
  const result = analyzeTopology([d],sim);
  assert.equal(state(result,'m').state,'live');
  assert.ok(!code(result,'voltage-conflict'));
  const {d:ct,contact} = feeder('currentTransformer');
  const secondary = element('motor','second',590);
  ct.scene.elements.push(secondary,wire('secondary-wire',contact,3,secondary,1));
  const split = analyzeTopology([ct],sim);
  assert.equal(state(split,'m').state,'live');
  assert.equal(state(split,'second').state,'unknown');
  assert.equal(state(split,'qf').state,'mixed');
});

test('bypassed switches, voltage conflict, dual supplies, earthing and closed loops get distinct diagnostics', () => {
  const {d,contact,bus} = feeder(), earth = element('earthingSwitch','earth',610);
  const aux = supply('aux',780);
  bus.electrical.voltageV=6600;
  d.scene.elements.push(aux,earth,wire('shunt',contact,1,contact,2),wire('dual',aux,1,bus,.75),
    wire('bond',bus,.1,earth,1));
  const run = (qf,ground,feed) => analyzeTopology([d],preview({main:{gen:'on',aux:feed,qf,earth:ground}}));
  const bypass = run('off','on','on');
  for (const id of ['bypass','live-ground','voltage-conflict','parallel-sources']) assert.ok(code(bypass,id),id);
  assert.equal(state(bypass,'m').state,'live');
  const loop = run('on','unknown','off');
  assert.ok(code(loop,'loop') && code(loop,'possible-ground'));
  assert.ok(!code(loop,'parallel-sources'));
  assert.ok(!code(run('off','off','off'),'live-ground'));
});

test('two independent incoming feeds and a bus coupler separate known and possible paths', () => {
  const {d,bus} = feeder(), aux = supply('aux',660), tie = element('breaker','tie',805);
  d.scene.elements.push(aux,tie,wire('feed',aux,1,tie,1),wire('link',tie,2,bus,.9));
  const run = (qf,tie) => analyzeTopology([d],preview({main:{gen:'on',aux:'on',qf,tie}}));
  assert.equal(state(run('off','off'),'m').state,'dead');
  assert.equal(state(run('off','on'),'m').state,'live');
  assert.equal(state(run('off','unknown'),'m').state,'unknown');
  assert.equal(state(run('on','unknown'),'m').state,'live');
  assert.equal(state(run('on','on'),'m').sources.length,2);
});

function cross() {
  const port = (id,target) => element('junction',id,240,{linkScreenId:target,
    electrical:{role:'port',terminal:1,voltageV:10000,peerId:id}});
  const source = supply('s',20), socket = port('port','other'), opposite = port('port','main');
  const motor = element('motor','m',440);
  const a = doc('main',source,socket,wire('w',source,1,socket,1));
  const b = doc('other',opposite,motor,wire('w',opposite,1,motor,1));
  return {a,b,socket,opposite};
}

test('cross-screen electrical paths require reciprocal endpoints and cannot collide on repeated local element IDs', () => {
  const {a,b} = cross();
  for (const [mode,expected] of [['on','live'],['off','dead'],['unknown','unknown']]) {
    const result=analyzeTopology([b,a],preview({main:{s:mode}}));
    assert.equal(state(result,'m','other').state,expected);
    assert.equal(result.islands,0);
    assert.ok(!code(result,'missing-peer'));
    assert.equal(state(result,'w','other').state,state(result,'w').state);
  }
});

test('missing, denied, stale, mismatched and foreign peer documents never contribute a source or cached data', () => {
  for (const change of [a => a.scene.projectId = 'wrong', a => a.revisionId = 'old',a => a.revisionRowVersion = '4',
    (_,p) => p.linkScreenId = 'bad',(_,p) => p.electrical.peerId = 'bad',(_,p) => p.electrical.voltageV = 400,
    (_,p) => delete p.electrical,a => a.scene.collector = {}]) {
    const {a,b,socket} = cross();
    change(a,socket);
    const sim = preview({main:{s:'on'}});
    for (const documents of [[b,a],[b]]) {
      const result = analyzeTopology(documents,sim);
      assert.equal(state(result,'m','other').state,'unknown');
      assert.deepEqual(state(result,'m','other').sources,[]);
      assert.ok(code(result,'missing-peer'));
    }
  }
});

test('long chain of junctions with an explicit return path is processed iteratively, independent of drawing order', () => {
  const source = supply('s',10), all = [source];
  let last = source;
  for (let i=0;i<900;i++) {
    const n = element('junction','j'+i,100+i*5);
    all.push(wire('w'+i,last,1,n,1),n);
    last = n;
  }
  all.push(wire('return',last,1,source,1));
  const result = analyzeTopology([doc('main',...all.reverse())],preview({main:{s:'on'}}));
  assert.equal(result.counts.live,all.length);
  assert.ok(code(result,'loop'));
});

test('a selected supply pole injects independently without using the spare pole as a short or an island', () => {
  const ac = supply('ac',20,2,'acSource'), load = element('motor','load',300);
  const d = doc('main',ac,load,wire('line',ac,2,load,1));
  const sim = preview({main:{ac:'on'}});
  const first = analyzeTopology([d],sim);
  assert.equal(first.islands,0);
  assert.equal(state(first,'ac').state,'live');
  assert.equal(state(first,'load').state,'live');
  const other = element('motor','other',480);
  d.scene.elements.push(other,wire('line2',ac,1,other,1));
  const next = analyzeTopology([d],sim);
  assert.equal(state(next,'other').state,'unknown');
  assert.equal(state(next,'ac').state,'mixed');
  assert.ok(code(next,'unconfigured-source'));
});

test('loss of the only source measurement never yields a dead confirmation, even behind an open pole', () => {
  const {d}=feeder();
  const lost=analyzeTopology([d],inputs({qf:position(false)}));
  assert.equal(lost.counts.dead,0);
  assert.equal(state(lost,'m').state,'unknown');
});

test('an unavailable port prevents an off local supply from implying a dead bus', () => {
  const {a,b}=cross();
  const local = supply('local',20);
  b.scene.elements.push(local,wire('branch',local,1,b.scene.elements[0],1));
  const sim = preview({main:{s:'on'},other:{local:'off'}});
  assert.equal(state(analyzeTopology([b,a],sim),'m','other').state,'live');
  const revoked=analyzeTopology([b],sim);
  assert.equal(state(revoked,'m','other').state,'unknown');
  assert.ok(code(revoked,'missing-peer'));
});

test('ground switch earthed mappings never convert contradictory or unmatched values into a confirmed ground', () => {
  const source = supply('s',10,0,'busbar');
  const contact = element('drawiconEarthSwitch','earth',200,{binding:binding('earth','state',
    [{value:'on',meaning:'earthed'},{value:'indeterminate',meaning:'earthed'}])});
  const d = doc('main',source,contact,wire('bond',source,.6,contact,0));
  const run = value => analyzeTopology([d],inputs({s:numeric(10),earth:sample({kind:'doublePoint',value})}));
  assert.ok(code(run('on'),'live-ground'));
  for (const value of ['off','intermediate','indeterminate']) {
    const result = run(value);
    assert.equal(state(result,'earth').contact,'unknown');
    assert.ok(code(result,'possible-ground') && !code(result,'live-ground'));
  }
});
