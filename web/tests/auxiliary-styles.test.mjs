import test from 'node:test';
import assert from 'node:assert/strict';
import postcss from 'postcss';
import fs from 'node:fs';
import {scopeAuxiliaryPrototype} from '../features/auxiliary/scope-prototype-css.mjs';
const prototype='/web/prototypes/aux-control-review/styles.css';
test('prototype selectors are contained without corrupting component names or keyframes',async()=>{
  const css=':root{--ink:blue}html[data-theme="dark"] .station-view-body,.panel>h2{color:red}body .main{margin:0}@media(min-width:800px){.bottom-navigation{height:64px}}@keyframes fade{0%{opacity:0}to{opacity:1}}';
  const result=await postcss([scopeAuxiliaryPrototype()]).process(css,{from:prototype});
  const rules=[];result.root.walkRules(rule=>{if(rule.parent.type==='atrule'&&rule.parent.name==='keyframes')return;rules.push(...rule.selectors);});
  assert.ok(rules.every(selector=>selector.startsWith('.aux-app')));
  assert.ok(rules.includes('.aux-app[data-theme="dark"] .station-view-body'));
  assert.ok(rules.includes('.aux-app .main'));
  assert.match(result.css,/@keyframes fade\{0%\{opacity:0\}to\{opacity:1\}\}/);
});
test('the prototype adapter leaves existing workspace styles untouched',async()=>{
  const css=':root{--ink:black}.workspace-panel h2{font-size:36px}';
  const result=await postcss([scopeAuxiliaryPrototype()]).process(css,{from:'/web/features/data/data.css'});
  assert.equal(result.css,css);
});
test('shared card styles are scoped to the native auxiliary surface and retain keyframes',async()=>{
  for(const file of ['card-styles.css','device-visuals.css']){
    const source=new URL('../prototypes/aux-device-cards-review/'+file,import.meta.url);
    const result=await postcss([scopeAuxiliaryPrototype()]).process(fs.readFileSync(source,'utf8'),{from:source.pathname});
    result.root.walkRules(rule=>{if(rule.parent.type==='atrule'&&/keyframes$/.test(rule.parent.name))return;assert.ok(rule.selectors.every(selector=>selector.startsWith('.aux-app.aux-native')));});
    if(file==='device-visuals.css')assert.match(result.css,/@keyframes fan-rotation/);
  }
});
