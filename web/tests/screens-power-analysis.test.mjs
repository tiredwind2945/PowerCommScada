import test from 'node:test';
import assert from 'node:assert/strict';
import directory from '../../contracts/equipment/v1/primary-wiring.example.json' with {type:'json'};
import drawing from '../../contracts/screens/v1/examples/primary-wiring.scene.json' with {type:'json'};
import {buildPowerNetwork} from '../features/screens/power-network.mjs';
import {analyzePower,traceSupply,compareSupply} from '../features/screens/power-analysis.mjs';

const item=(key,pins,extra)=>({key,label:key,locations:[{screenId:'s',elementId:key}],kind:'motor',pins,...extra});
const bus=(key,voltageV=10000,extras)=>item(key,[0],{kind:'busbar',voltageV,ratedPin:0,...extras});
const source=(key,v)=>bus(key,v,{sourcePin:0});
const breaker=key=>item(key,[1,2],{kind:'breaker',contact:true});
const transformer=(key,pins=[1,2])=>item(key,pins,{kind:'transformer',transfer:true});
const load=key=>item(key,[1]);
const link=(a,b,ap=0,bp=0)=>({a,b,ap,bp,kind:'model'});
const pair=(a,id,b)=>[link(a,id,0,1),link(id,b,2,0)];
const net=(items,links)=>({items,links,issues:[],skipped:0});
const run=(n,values)=>analyzePower(n,new Map(Object.entries(values)));
const codes=report=>report.issues.map(i=>i.code);
const pathKeys=path=>path.steps.map(s=>s.item.key);
const double=()=>net([source('a'),source('b'),breaker('qa'),breaker('qb'),bus('common'),load('fan')],
  [...pair('a','qa','common'),...pair('b','qb','common'),link('common','fan',0,1)]);
const normal={a:'on',b:'on',qa:'on',qb:'off'};

test('trace starts at the source pole and terminates on the requested side of an open contact',()=>{
  const report=run(double(),normal);
  assert.deepEqual(pathKeys(traceSupply(report,'fan',1).paths[0]),['a','qa','common','fan']);
  assert.deepEqual(pathKeys(traceSupply(report,'qb',1).paths[0]),['b','qb']);
  assert.deepEqual(pathKeys(traceSupply(report,'qb',2).paths[0]),['a','qa','common','qb']);
  assert.equal(traceSupply(report,'fan',9).total,0);
  assert.equal(report.supplied.length,2);
  assert.equal(report.islands.length,0);
  assert.equal(report.backfeeds.length,0);
  assert(codes(report).includes('both-live'));
});

test('split supply requires an actual separation in the same design network',()=>{
  const model=double();
  assert.deepEqual(run(model,normal).supplied.map(g=>g.separation),['split','split']);
  const pending=run(model,{...normal,qb:'unknown'});
  assert.deepEqual(pending.supplied.map(g=>g.separation),['unknown','unknown']);
  const both=run(model,{...normal,qb:'on'});
  assert.deepEqual(both.supplied.map(g=>g.separation),[null]);
  const separate=net([source('a'),source('b')],[]);
  assert.deepEqual(run(separate,normal).supplied.map(g=>g.separation),[null,null]);
});

test('outage compares one immutable network per terminal, including partial outages and restoration',()=>{
  const model=double(),prior=structuredClone(model);
  const first=run(model,normal),second=run(model,{...normal,qa:'off'});
  const diff=compareSupply(first,second);
  assert.deepEqual(diff.counts,{lost:2,partial:2,uncertain:0,restored:0,resolved:0});
  assert.deepEqual(diff.changes.find(c=>c.item.key==='qa').pins,[{pin:2,before:'live',after:'dead'}]);
  assert.equal(second.islands.length,1);
  assert.equal(second.islands[0].type,'dead');
  assert.deepEqual(second.islands[0].boundary.map(i=>i.key).sort(),['qa','qb']);
  const restored=run(model,{...normal,qa:'off',qb:'on'});
  assert.equal(compareSupply(second,restored).counts.restored,4);
  assert.equal(restored.screens.get('s').get('fan').state,'live');
  assert.deepEqual(model,prior);
  assert.throws(()=>compareSupply(first,run(double(),normal)),/同一接线/);
});

test('unknown input and unresolved peer never prove an outage',()=>{
  const model=double(),old=run(model,normal),r=run(model,{...normal,qa:'stale'});
  assert.equal(r.islands.find(i=>i.items.some(m=>m.key==='fan')).type,'possible');
  assert.equal(r.entries.get('fan').state,'unknown');
  assert.equal(traceSupply(r,'fan',1).paths[0].possible,true);
  assert.equal(compareSupply(old,r).counts.lost,0);
  model.items[4].uncertainPins=[0];
  const open=run(model,{...normal,qa:'off'});
  assert.equal(open.islands[0].type,'incomplete');
  assert.equal(open.entries.get('fan').state,'unknown');
  assert.equal(run(net([bus('n'),load('m')],[link('n','m',0,1)]),{}).islands[0].type,'unconfigured');
});

test('parallel sources are distinct, opening the tie removes backfeed even if both poles are live',()=>{
  const grid=double();
  const parallel=run(grid,{...normal,qb:'on'});
  assert.equal(traceSupply(parallel,'fan',1).total,2);
  assert(codes(parallel).includes('parallel-sources'));
  assert.equal(parallel.backfeeds.length,0);
  const feeding=run(grid,{...normal,qb:'on',a:'off'});
  assert.equal(feeding.entries.get('a').state,'live');
  assert.deepEqual(feeding.backfeeds.map(b=>[b.code,b.possible]),[['reverse-source',false]]);
  assert.equal(run(grid,{...normal,a:'off',qa:'off',qb:'on'}).backfeeds.length,0);
  const candidate=run(grid,{...normal,a:'unknown',qb:'unknown'});
  assert(candidate.backfeeds[0].possible);
  const trace=traceSupply(candidate,'a',0,candidate.backfeeds[0]);
  assert.equal(trace.total,1);
  assert.equal(trace.paths[0].source.key,'b');
  assert.equal(trace.paths[0].possible,true);
});

test('shorter unknown shortcut cannot hide a longer definite path, and a fixed shunt is diagnosed',()=>{
  const grid=double();
  grid.items.push(breaker('shortcut'),bus('intermediate'));
  grid.links[1]=link('qa','intermediate',2,0);
  grid.links.push(link('intermediate','common'),...pair('a','shortcut','common'));
  const report=run(grid,normal);
  const route=traceSupply(report,'fan',1);
  assert.equal(route.total,1);
  assert.equal(route.paths[0].possible,false);
  assert(pathKeys(route.paths[0]).includes('intermediate'));
  grid.links.push(link('a','common'));
  const conflict=run(grid,normal);
  assert(codes(conflict).includes('bypass'));
  assert(codes(conflict).includes('loop'));
});

test('ground contact, pending contact and voltage boundaries are classified independently',()=>{
  const grid=net([source('a',110000),bus('b'),breaker('q'),item('earth',[1],{earthSwitch:true})],
    [...pair('a','q','b'),link('b','earth',0,1)]);
  const on=run(grid,{a:'on',q:'on',earth:'on'});
  assert(codes(on).includes('voltage-conflict'));
  assert(on.issues.find(i=>i.code==='live-ground' && i.severity==='error'));
  const unknown=run(grid,{a:'on',earth:'on'});
  assert(codes(unknown).includes('possible-voltage'));
  assert(codes(unknown).includes('possible-ground'));
  assert(!codes(unknown).includes('live-ground'));
  const off=run(grid,{a:'on',q:'off',earth:'off'});
  assert(codes(off).includes('open-voltage'));
  assert(!codes(off).includes('voltage-conflict'));
  assert(!codes(off).includes('possible-ground'));
});

test('reversed winding numbering uses rated sections, not terminal order or a presumed power direction',()=>{
  const grid=net([source('high',110000),source('low'),transformer('t')],pair('low','t','high'));
  const report=run(grid,{high:'off',low:'on'});
  const risk=report.backfeeds.find(r=>r.code==='reverse-winding');
  assert.deepEqual([risk.key,risk.via,risk.pin,risk.possible],['t',1,2,false]);
  assert.deepEqual(pathKeys(traceSupply(report,risk.key,risk.pin,risk).paths[0]),['low','t']);
  assert(!codes(report).includes('voltage-conflict'));
  assert(!codes(run(grid,{high:'on',low:'off'})).includes('reverse-winding'));
  assert(!codes(run(grid,{high:'on',low:'on'})).includes('reverse-winding'));
  const uncertain=run(grid,{high:'unknown',low:'on'});
  const potential=uncertain.backfeeds.find(r=>r.code==='reverse-winding');
  assert(potential.possible);
  assert(traceSupply(uncertain,'t',potential.pin,potential).paths[0].possible);
});

test('three windings, cascaded transformers and a parallel independent supply',()=>{
  const grid=net([source('low'),bus('mid',35000),bus('high',110000),bus('extra',6000),
    transformer('a',[1,2,3]),transformer('b')],
    [...pair('low','a','mid'),link('extra','a',0,3),...pair('mid','b','high')]);
  const reverse=run(grid,{low:'on'});
  const risks=reverse.backfeeds.filter(r=>r.code==='reverse-winding');
  assert.deepEqual(risks.map(r=>r.key),['a','b']);
  assert.deepEqual(pathKeys(traceSupply(reverse,'b',2,risks[1]).paths[0]),['low','a','mid','b']);
  grid.items.push(transformer('parallel'));
  grid.links.push(...pair('low','parallel','high'));
  const ring=run(grid,{low:'on'});
  assert(codes(ring).includes('loop'));
  assert.equal(ring.backfeeds.length,0);
});

test('instrument secondary does not create an electrical path into the primary',()=>{
  const grid=net([source('s'),item('ct',[1,2,3,4],{kind:'currentTransformer',conductor:true}),load('m')],
    [link('s','ct',0,1),link('ct','m',3,1)]);
  const report=run(grid,{s:'on'});
  assert.equal(report.terminal('ct',2).state,'live');
  assert.equal(report.terminal('ct',3).state,'unknown');
  assert.equal(traceSupply(report,'m',1).total,0);
});

test('partial drawings use missing model leads without adding an artificial loop',()=>{
  const scene=structuredClone(drawing);
  scene.elements=scene.elements.filter(e=>e.id!=='lead-m1-in');
  scene.elements.find(e=>e.id==='node-bus-110').electrical={role:'source',terminal:0,voltageV:110000,threshold:1};
  const grid=buildPowerNetwork([{scene},{scene:{...scene,screenId:'peer'}}],directory);
  const report=run(grid,{'node/bus-110':'on','device/qf1':'on'});
  assert(!codes(report).includes('loop'));
  assert.equal(report.screens.get('peer').get('device-m1').state,'live');
  assert.equal(traceSupply(report,'device/m1',1).total,1);
  assert.equal(report.backfeeds.length,0);
});

test('bounded path list retains exact source count and deep radial circuits do not recurse',()=>{
  const grid=net([bus('start')],[]),states={};
  let prev='start';
  for (let i=0;i<6000;i++) {
    const key='v'+i;
    grid.items.push(bus(key));
    grid.links.push(link(prev,key));
    prev=key;
  }
  for (let i=0;i<18;i++) {
    const key='s'+i;
    grid.items.push(source(key));
    grid.links.push(link('start',key));
    states[key]='on';
  }
  const trace=traceSupply(run(grid,states),prev,0);
  assert.equal(trace.total,18);
  assert.equal(trace.paths.length,16);
  assert.equal(trace.paths[0].steps.length,6002);
});
