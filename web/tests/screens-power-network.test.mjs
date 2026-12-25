import test from 'node:test';
import assert from 'node:assert/strict';
import catalog from '../../contracts/equipment/v1/primary-wiring.example.json' with {type:'json'};
import drawing from '../../contracts/screens/v1/examples/primary-wiring.scene.json' with {type:'json'};
import {createElement,createScene,validateScene} from '../features/screens/model.mjs';
import {connectPorts} from '../features/screens/wiring.mjs';
import {retargetPrimaryLead} from '../features/screens/primary-references.mjs';
import {buildPowerNetwork} from '../features/screens/power-network.mjs';

const element=(kind,id,y,options={})=>({...createElement(kind,100,y),id,...options});
const wire=(id,a,pa,b,pb)=>element('wire',id,0,connectPorts(a,pa,b,pb));
const sheet=(id,...elements)=>({...createScene(catalog.projectId,id,'配电图'),elements});
const modelSheet=id=>({...structuredClone(drawing),screenId:id});
const find=(scene,id)=>scene.elements.find(e=>e.id===id);
const doc=scene=>({scene,revisionId:'draft',revisionRowVersion:'4',rowVersion:'2'});
const at=(result,screenId,elementId)=>result.items.find(i=>i.locations.some(l=>l.screenId===screenId&&l.elementId===elementId));
const checkLinks=result=>{
  const items=new Map(result.items.map(i=>[i.key,i]));
  assert.equal(items.size,result.items.length);
  for (const {a,ap,b,bp} of result.links) {
    assert(items.get(a)?.pins.includes(ap));
    assert(items.get(b)?.pins.includes(bp));
    assert.notEqual(a,b);
  }
};

test('overlapping primary drawings share devices, nodes and leads without duplicating connectivity',()=>{
  const a=modelSheet('main'), b=modelSheet('detail');
  b.elements.reverse();
  find(b,'node-bus-110').electrical={role:'source',terminal:0,voltageV:110000,threshold:5};
  find(b,'lead-qf1-in').id='renamed';
  assert.deepEqual(validateScene(b),[]);
  const original=structuredClone([a,b,catalog]);
  const result=buildPowerNetwork([doc(a),doc(b)],catalog);
  checkLinks(result);
  assert.deepEqual(result.issues,[]);
  assert.equal(result.items.length,11);
  assert(result.items.every(i=>i.locations.length===2 && i.stationId==='station-1'));
  assert.equal(result.links.length,10);
  assert(result.links.every(l=>l.kind==='anchor'));
  assert.equal(at(result,'main','lead-qf1-in'),at(result,'detail','renamed'));
  assert.equal(at(result,'main','node-bus-110').sourcePin,0);
  assert.equal(at(result,'main','device-qf1').contact,true);
  assert.equal(at(result,'main','device-t1').transfer,true);
  assert.equal(at(result,'detail','device-m1').label,'1 号电机');
  assert.deepEqual([a,b,catalog],original);
});

test('unshown model terminals stay in the graph and partially drawn leads take precedence',()=>{
  const bare=buildPowerNetwork([],catalog);
  checkLinks(bare);
  assert.equal(bare.items.length,6);
  assert(bare.items.every(i=>i.locations.length===0));
  assert.equal(bare.links.length,5);
  assert(bare.links.every(l=>l.kind==='model'));
  const scene=modelSheet('detail');
  scene.elements=scene.elements.filter(e=>e.equipmentId==='m1' || e.primaryRef.role==='node' && e.primaryRef.nodeId==='motor-in');
  assert.deepEqual(validateScene(scene),[]);
  const partial=buildPowerNetwork([doc(scene)],catalog);
  assert.equal(partial.links.filter(l=>l.kind==='model').length,4);
  assert.equal(partial.links.filter(l=>l.kind==='anchor').length,2);
  assert.deepEqual(partial.issues,[]);
  const directory=structuredClone(catalog);
  directory.primaryWiring.devices[2].terminals[0].nodeId='';
  const open=buildPowerNetwork([],directory);
  assert.equal(open.links.length,4);
  const missing=open.issues.find(i=>i.code==='loose-terminal');
  assert.equal(missing.key,open.items.find(i=>i.equipmentId==='m1').key);
  assert.match(missing.message,/T1/);
});

test('conflicting leads never bridge two model nodes, even with the tag removed',()=>{
  for (const unmarked of [false,true]) {
    const old=retargetPrimaryLead(modelSheet('old'),'lead-m1-in','node-bus-10');
    if (unmarked) delete find(old,'lead-m1-in').primaryRef;
    assert.deepEqual(validateScene(old),[]);
    const result=buildPowerNetwork([doc(old),doc(modelSheet('new'))],catalog);
    checkLinks(result);
    assert.equal(result.links.length,10);
    assert(result.issues.some(i=>i.code==='primaryMismatch' && i.screenId==='old' &&
      i.elementId==='lead-m1-in' && i.severity==='error'));
    assert.equal(at(result,'old','lead-m1-in'),undefined);
    assert.deepEqual(at(result,'new','device-m1').uncertainPins,[1]);
    assert.deepEqual(at(result,'new','node-bus-10').uncertainPins,[0]);
    const lead=at(result,'new','lead-m1-in');
    assert(result.links.some(l=>l.a===lead.key && l.b===at(result,'new','node-motor-in').key));
  }
});

test('invalid device, terminal or voltage identity forces model fallback without using stale references',()=>{
  for (const change of [s=>find(s,'device-m1').kind='generator',
    s=>find(s,'node-motor-in').electrical.voltageV=6000,
    s=>find(s,'lead-m1-in').primaryRef.terminalId='old']) {
    const scene=modelSheet('main');
    change(scene);
    const result=buildPowerNetwork([doc(scene)],catalog);
    checkLinks(result);
    assert(result.issues.some(i=>i.code==='primaryMismatch' && i.elementId==='lead-m1-in'));
    assert(result.links.some(l=>l.kind==='model' && l.a===result.items.find(i=>i.equipmentId==='m1').key));
    assert(!result.items.some(i=>i.sourcePin!==undefined));
  }
});

test('without a directory, only explicit drawing anchors count, even for primary elements',()=>{
  const documents=['a','b'].map(id=>({scene:modelSheet(id),revisionId:'live'}));
  const before=structuredClone(documents);
  const result=buildPowerNetwork(documents);
  checkLinks(result);
  assert.deepEqual(result.issues,[]);
  assert.equal(result.items.length,22);
  assert.equal(result.links.length,20);
  assert.equal(at(result,'a','device-qf1').label,'101 断路器');
  assert.notEqual(at(result,'a','device-qf1'),at(result,'b','device-qf1'));
  const sheets=new Map(result.items.map(i=>[i.key,i.locations[0].screenId]));
  assert(result.links.every(l=>sheets.get(l.a)===sheets.get(l.b)));
  assert.deepEqual(documents,before);
});

test('a common name, equipment ID, position or ordinary hyperlink never short-circuits a drawing',()=>{
  const contact=element('breaker','q',90,{text:'101',equipmentId:'qf1'});
  const a=sheet('a',{...contact,linkScreenId:'b'}),b=sheet('b',{...contact,linkScreenId:'a'});
  const result=buildPowerNetwork([doc(a),doc(b)],catalog);
  assert.equal(result.links.length,5);
  const left=at(result,'a','q'),right=at(result,'b','q');
  assert.equal(left.label,'101 断路器');
  assert.notEqual(left,right);
  assert(result.links.every(l=>![l.a,l.b].includes(left.key) && ![l.a,l.b].includes(right.key)));
});

test('only reciprocal equal-voltage ports create one external link, including terminal zero',()=>{
  const bus=element('busbar','from',80,{linkScreenId:'b',electrical:{role:'port',terminal:0,peerId:'to',voltageV:10000}});
  const node=element('junction','to',150,{linkScreenId:'a',electrical:{role:'port',terminal:1,peerId:'from',voltageV:10000}});
  const a=doc(sheet('a',bus)),b=doc(sheet('b',node));
  const correct=buildPowerNetwork([b,a]);
  assert.deepEqual(correct.issues,[]);
  assert.deepEqual(correct.links,[{a:at(correct,'a','from').key,ap:0,b:at(correct,'b','to').key,bp:1,kind:'port'}]);
  for (const peer of [null,{...node,linkScreenId:'elsewhere'},
    {...node,electrical:{...node.electrical,voltageV:6000}}]) {
    const result=buildPowerNetwork(peer?[a,doc(sheet('b',peer))]:[a]);
    assert.equal(result.links.length,0);
    assert.deepEqual(at(result,'a','from').uncertainPins,[0]);
    assert(result.issues.some(i=>i.code==='missing-peer' && i.screenId==='a' && i.severity==='error'));
  }
});

test('device classifications retain zero-based terminals and separate instrumentation, ground and switches',()=>{
  const devices=['currentTransformer','voltageTransformer','drawiconYYD','drawiconSwitch',
    'drawiconEarthSwitch','ground','terminal','tieLine','capacitor','relay'];
  const result=buildPowerNetwork([doc(sheet('s',...devices.map((k,i)=>element(k,k,50*i))))]);
  const item=k=>at(result,'s',k);
  assert.deepEqual(item('currentTransformer').pins,[1,2,3,4]);
  assert(item('currentTransformer').conductor);
  assert(!item('voltageTransformer').conductor);
  assert.deepEqual(item('drawiconYYD').pins,[0,1,2]);
  assert(item('drawiconYYD').transfer);
  assert.deepEqual(item('drawiconSwitch').pins,[0,1]);
  assert(item('drawiconSwitch').contact);
  assert(item('drawiconEarthSwitch').earthSwitch && !item('drawiconEarthSwitch').contact);
  assert(item('ground').ground && item('terminal').conductor && item('tieLine').conductor);
  assert(!item('capacitor').conductor && !item('relay').conductor);
});

test('power sources apply only at designated poles and loose wires add uncertainty at the open end',()=>{
  const source=element('acSource','incoming',20,
    {electrical:{role:'source',terminal:1,voltageV:10000,threshold:0}});
  const motor=element('motor','load',400);
  const lead=wire('lead',source,2,motor,1);
  const loose=wire('loose',source,1,motor,1);
  delete loose.endAnchor;
  const scene=sheet('s',loose,lead,source,motor,element('generator','generator',250));
  const result=buildPowerNetwork([doc(scene)]);
  checkLinks(result);
  assert.equal(at(result,'s','incoming').sourcePin,1);
  assert.deepEqual(at(result,'s','incoming').uncertainPins,[2]);
  assert.deepEqual(at(result,'s','loose').uncertainPins,[2]);
  assert.equal(result.links.length,3);
  assert.equal(at(result,'s','generator').sourcePin,1);
  assert.equal(result.issues.filter(i=>i.code==='unconfigured-source').length,2);
  assert(result.issues.some(i=>i.code==='loose-wire' && i.elementId==='loose'));
});

test('collectors are excluded and mixed revisions, repeated sheets, repeated electrical IDs or wrong projects rejected',()=>{
  const a=doc(modelSheet('main')),b=doc(modelSheet('peer'));
  const result=buildPowerNetwork([a,{...b,scene:{...b.scene,collector:{}}}]);
  assert.equal(result.skipped,1);
  assert.equal(result.items.length,11);
  for (const invalid of [a,{...b,revisionId:'elsewhere'},{...b,revisionRowVersion:'5'},
    {...b,scene:{...b.scene,projectId:'another'}}])
    assert.throws(()=>buildPowerNetwork([a,invalid]),/修订/);
  assert.throws(()=>buildPowerNetwork([a],{...catalog,projectId:'another'}),/修订/);
  assert.throws(()=>buildPowerNetwork([doc(sheet('main',element('motor','m',20),element('motor','m',80)))]),/重复/);
  assert.throws(()=>buildPowerNetwork(Array(101).fill(a)),/100/);
});

test('pure geometry lines are summarized once per drawing, without adding artificial islands',()=>{
  const a=sheet('a',element('wire','divider',20),element('wire','decorative',40));
  const b=sheet('b',element('wire','border',60));
  const report=buildPowerNetwork([doc(a),doc(b)]);
  assert.deepEqual(report.items,[]);
  assert.deepEqual(report.links,[]);
  assert.deepEqual(report.issues.map(i=>[i.screenId,i.elementId,i.code,i.severity]),[
    ['a','divider','geometry-only','warning'],['b','border','geometry-only','warning']]);
  assert.match(report.issues[0].message,/2 条/);
});
