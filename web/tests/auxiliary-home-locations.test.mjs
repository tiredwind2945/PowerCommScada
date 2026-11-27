import test from 'node:test';
import assert from 'node:assert/strict';
import {homeLocationChoices} from '../features/auxiliary/v2/home-locations.mjs';
import {scopedLocations,chooseLocation} from '../features/auxiliary/location-model.mjs';
import {homeSystems,renderHomeNavigation} from '../features/auxiliary/v2/home-overview.mjs';
const context={stationId:'s',equipmentIds:['environment']};
const catalog=[3,1,2].map(n=>({screenId:'floor-'+n,name:`控制楼 ${n}F`,equipmentIds:['environment'],overBudget:false}));
const esc=value=>String(value).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
const systems=homeSystems([],{alarmReady:true},[]);
const render=extra=>renderHomeNavigation({systems,query:'',expandedId:'environment',locationExpandedId:'environment',locationsBySystem:{environment:homeLocationChoices(catalog,context)},esc,icon:()=>'',...extra});
test('tree floor choices match the existing location view without inventing or broadening associations',()=>{
 const entries=[...catalog,{screenId:'foreign',name:'其他站三层',equipmentIds:['elsewhere']},{screenId:'empty-station',name:'本站图',stationId:'s',equipmentIds:[]},{screenId:'reference',name:'工程参考图',projectReference:true,equipmentIds:[]}];
 const before=structuredClone(entries),choices=homeLocationChoices(entries,context);
 assert.deepEqual(new Set(choices.map(c=>c.screenId)),new Set(scopedLocations(entries,context).map(e=>e.screenId)));
 assert.deepEqual(choices.filter(c=>c.screenId.startsWith('floor-')).map(c=>c.label),['控制楼 1F','控制楼 2F','控制楼 3F']);
 for(const choice of choices)assert.equal(chooseLocation(entries,context,choice.screenId),choice.screenId);
 assert.deepEqual(homeLocationChoices(entries,{stationId:'other',equipmentIds:[]}).map(c=>c.screenId),['reference']);
 assert.deepEqual(entries,before);
});
test('every subsystem gets one location entry and actual floor children retain their identities',()=>{
 const html=render({});
 assert.equal((html.match(/<span>位置视图<\/span>/g)||[]).length,8);
 for(let n=1;n<=3;n++)assert.match(html,new RegExp(`data-home-screen="floor-${n}"`));
 assert.match(html,/data-home-location="inspection" disabled/);
 assert.match(html,/data-home-location="emergency" disabled/);
 const empty=render({locationsBySystem:{}});assert.equal((empty.match(/<span>位置视图<\/span>/g)||[]).length,8);assert.doesNotMatch(empty,/data-home-screen=/);
});
test('floor search opens the matching module and location branch and escapes drawing labels',()=>{
 const html=render({query:'3F',expandedId:null,locationExpandedId:null});
 assert.match(html,/aria-label="收起环境监控" aria-expanded="true"/);
 assert.match(html,/aria-label="收起环境监控位置视图" aria-expanded="true"/);
 assert.match(html,/data-home-screen="floor-3"/);assert.doesNotMatch(html,/data-home-screen="floor-1"|data-home-diagram=/);
 const malicious=render({locationsBySystem:{environment:[{screenId:'floor-safe',label:'<img onerror="bad">',disabled:true}]}});
 assert.doesNotMatch(malicious,/<img onerror=/);assert.match(malicious,/&lt;img onerror=&quot;bad&quot;>/);
 assert.match(malicious,/title="&lt;img onerror=&quot;bad&quot;>" disabled/);
});
test('over-budget entries remain disabled exactly as in the location view',()=>{
 const entries=[{...catalog[0],overBudget:true}];
 assert.equal(homeLocationChoices(entries,context)[0].disabled,true);
 assert.equal(chooseLocation(entries,context,entries[0].screenId),'');
});
