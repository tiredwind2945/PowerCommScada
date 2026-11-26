import test from 'node:test';
import assert from 'node:assert/strict';
import postcss from 'postcss';
import {scopeAuxiliaryStyles} from '../features/auxiliary/scope-native-css.mjs';
const css=async(name,input)=>{const source=new URL('../features/auxiliary/v2/'+name,import.meta.url);return (await postcss([scopeAuxiliaryStyles()]).process(input,{from:source.pathname+source.search})).css;};
test('copied prototype selectors are confined to the auxiliary root',async()=>{
 const result=await css('styles.css','html[data-theme] .panel {color:red} button {padding:0} @keyframes pulse {from{opacity:0}to{opacity:1}}');
 assert.match(result,/\.aux-app\[data-theme\] \.panel/);assert.match(result,/\.aux-app button/);assert.match(result,/from\{opacity:0\}/);
});
test('live surface keeps its inner #app height anchor instead of renaming it to the root',async()=>{
 const input='.aux-app[data-shell-embedded="true"] > #app {height:100%}';
 assert.equal(await css('live-surface.css',input),input);
 assert.equal(await css('live-surface.css?url',input),input);
});
test('host-frame and already scoped portal rules keep their real DOM boundaries',async()=>{
 const frame='.pc-app-shell:has(.aux-v2-frame) > .pc-brand-bar {display:none}';
 const portal='.aux-native .drawer {position:absolute}';
 assert.equal(await css('frame.css',frame),frame);assert.equal(await css('connected.css',portal),portal);
});
