import assert from 'node:assert/strict';
import test from 'node:test';
import {evaluateDisplayRules, previewDisplayRules, validateDisplayRules} from '../features/screens/display-rules.mjs';
import {collectBindings, createElement, createScene, validateScene} from '../features/screens/model.mjs';
import {referenceKey} from '../features/data/model.mjs';

const bind = (pointId, property = 'value') => ({pointId,nodeId:'node',property,unit:'',decimals:1,states:[]});
const value = {...createElement('value'),id:'meter',binding:bind('power')};
const breaker = {...createElement('breaker'),id:'switch',binding:bind('qf','state'),statusBindings:{trip:bind('trip','state')}};
const byId = new Map([[value.id,value],[breaker.id,breaker]]);
const condition = {source:'primary',op:'gte',value:'10'};
const trip = {elementId:breaker.id,source:'trip',op:'eq',value:'1'};
const base = {match:'all',conditions:[condition],effect:'highlight',text:'',color:'#2384d2'};
const warning = {match:'all',conditions:[condition,trip],effect:'label',text:'跳闸',color:'#c33b33'};
const unknown = {hidden:false,unknown:true};
const normal = {hidden:false,unknown:false};
const high = {...normal,highlight:true,color:base.color};
const good = {validity:'good',freshness:'fresh',test:false,substituted:false,raw:null};
const read = (value, binding = byId.get('meter').binding, quality = good) => ({confirmed:true,state:{availability:'current',
  nodeId:binding.nodeId,point:{pointId:binding.pointId,value,quality}}});
const powerKey = referenceKey(value.binding), tripKey = referenceKey(breaker.statusBindings.trip);
const power = n => ({[powerKey]:read({kind:'float64',value:n})});
const alarm = b => ({[tripKey]:read({kind:'singlePoint',value:b},breaker.statusBindings.trip)});
const evaluate = (rules, readings) => evaluateDisplayRules({...value,displayRules:rules},byId,readings);
const compare = (raw,op,target) => evaluate([{...base,conditions:[{...condition,op,value:target}]}],{[powerKey]:read(raw)});

test('display rules validate same-scene references, never adding subscriptions or executing expressions', () => {
  const scene = {...createScene('p','s','监视'),elements:[{...value,displayRules:[warning,base]},breaker]};
  assert.deepEqual(validateScene(scene),[]);
  assert.deepEqual(collectBindings(scene),collectBindings({...scene,elements:[value,breaker]}));
  const invalid = {...scene,elements:[scene.elements[0]]};
  assert.match(validateScene(invalid).join(),/引用的图元不存在/);
  assert.equal(validateDisplayRules(Array(8).fill({...base,conditions:Array(8).fill(condition)}),byId),'');
  for (const rules of [null,{},[],Array(9).fill(base),[null],[{...base,conditions:Array(9).fill(condition)}],
    [{...base,conditions:[]}],[{...base,match:'script'}],[{...base,effect:'write'}],[{...base,script:'do()'}],
    [{...warning,text:' '}],[{...base,text:'字'.repeat(65)}],[{...base,color:'url(x)'}],[{...base,color:'#fff'}]])
    assert.ok(validateDisplayRules(rules,byId));
  for (const item of [null,{}, {...trip,elementId:''},{...trip,elementId:undefined},{...condition,pointId:'other'},
    {...condition,op:'constructor'},{...condition,source:'x'},{...condition,value:0},{...condition,value:''},
    {...condition,value:'9'.repeat(65)}]) assert.ok(validateDisplayRules([{...base,conditions:[item]}], byId));
});

test('first match wins, including labels from other devices, even for mutual display references', () => {
  const rules = [warning,base], visible = {...normal,color:warning.color,text:warning.text};
  const readings = {...power(10),...alarm(true)};
  assert.deepEqual(evaluate(rules,readings),visible);
  assert.deepEqual(evaluate(rules,{...power(10),...alarm(false)}),high);
  assert.deepEqual(evaluate([base,warning],readings),high);
  assert.deepEqual(evaluate(rules,power(10)),unknown);
  const map = new Map(byId);
  map.set(breaker.id,{...breaker,displayRules:[{...base,conditions:[{...condition,elementId:value.id}]}]});
  assert.deepEqual(evaluateDisplayRules({...value,displayRules:rules},map,readings),visible);
  assert.deepEqual(evaluateDisplayRules(value,map,readings),normal);
});

test('only unknown dependencies that can change a result block a rule', () => {
  const all = {...warning,effect:'hide'}, any = {...all,match:'any'};
  for (const conditions of [[condition,trip],[trip,condition]]) {
    assert.deepEqual(evaluate([{...all,conditions}],power(5)),normal);
    assert.deepEqual(evaluate([{...any,conditions}],power(5)),unknown);
    assert.deepEqual(evaluate([{...all,conditions}],power(12)),unknown);
    assert.deepEqual(evaluate([{...any,conditions}],power(12)),{...normal,hidden:true});
  }
  const show = {...base,effect:'show'};
  assert.deepEqual(evaluate([show],power(11)),normal);
  assert.deepEqual(evaluate([show],power(3)),{...normal,hidden:true});
  assert.deepEqual(evaluate([show],{}),unknown);
  assert.deepEqual(evaluateDisplayRules({displayRules:[show]},byId, power(80)),unknown);
});

test('untrusted samples never trigger hide or suppress the unknown marker', () => {
  const sample = power(20)[powerKey];
  for (const item of [null,{...sample,confirmed:false},{...sample,state:{...sample.state,nodeId:'other'}},
    {...sample,state:{...sample.state,point:{...sample.state.point,pointId:'other'}}},
    {...sample,state:{...sample.state,availability:'stale'}}, {...sample,state:null},
    ...[undefined,{validity:'bad'},{validity:'suspect'},{freshness:'stale'},{freshness:'unknown'},{test:true},{substituted:true}]
      .map(partial => read(sample.state.point.value,value.binding,partial ? {...good,...partial} : null))])
    assert.deepEqual(evaluate([{...base,effect:'hide'}],{[powerKey]:item}),unknown);
});

test('numeric comparison preserves 64-bit counters and decimals without display rounding', () => {
  assert.deepEqual(compare({kind:'uint64',value:'18446744073709551615'},'gt','18446744073709551614'),high);
  assert.deepEqual(compare({kind:'uint64',value:'18446744073709551615'},'eq','18446744073709551614'),normal);
  assert.deepEqual(compare({kind:'int64',value:'-9223372036854775808'},'lt','-9223372036854775807'),high);
  const decimal = {kind:'decimal',coefficient:'-5377',scale:5};
  for (const [op,target] of [['eq','-5.377e-2'],['lte','-.05377'],['gte','-0.0537700'],['lt','-.05'],['ne','0']])
    assert.deepEqual(compare(decimal,op,target),high);
  assert.deepEqual(compare({kind:'float64',value:1.005},'lt','1.006'),high);
  assert.deepEqual(compare({kind:'float64',value:NaN},'ne','1'),unknown);
  for (const text of ['0x10','1+1','Infinity','1e-9999','.', ' ']) assert.deepEqual(compare(decimal,'ne',text),unknown);
});

test('discrete inputs use raw values and preserve contradictory double-point states', () => {
  assert.deepEqual(compare({kind:'singlePoint',value:false},'eq','0'),high);
  assert.deepEqual(compare({kind:'singlePoint',value:true},'ne','false'),high);
  assert.deepEqual(compare({kind:'singlePoint',value:false},'ne','off'),unknown);
  assert.deepEqual(compare({kind:'doublePoint',value:'off'},'eq','off'),high);
  for (const value of ['intermediate','indeterminate']) assert.deepEqual(compare({kind:'doublePoint',value},'ne','off'),unknown);
  assert.deepEqual(compare({kind:'enumeration',code:'01'},'eq','1'),normal);
  assert.deepEqual(compare({kind:'text',value:'开'},'eq','开'),high);
  assert.deepEqual(compare({kind:'text',value:'10'},'gt','2'),unknown);
});

test('local simulation uses the same decision ordering without modifying scene or samples', () => {
  const input = {...value,displayRules:[warning,base]}, original = structuredClone(input);
  const samples = new Map([[powerKey,{kind:'number',value:'12'}],[tripKey,{kind:'singlePoint',value:'true'}]]);
  assert.deepEqual(previewDisplayRules(input,byId,samples),{index:0,display:evaluate(input.displayRules,{...power(12),...alarm(true)})});
  samples.set(tripKey,{kind:'singlePoint',value:'false'});
  assert.deepEqual(previewDisplayRules(input,byId,samples),{index:1,display:high});
  samples.delete(tripKey);
  assert.deepEqual(previewDisplayRules(input,byId,samples),{index:0,display:unknown});
  assert.deepEqual(input,original);
});
