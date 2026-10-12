import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import {kinds, createElement, createScene, validateScene, displayState, collectBindings} from '../features/screens/model.mjs';
import {monitoringSymbols} from '../features/screens/monitoring-catalog.mjs';
import {captureComponent, instantiateComponent, validateComponent} from '../features/screens/components.mjs';
import {arrangeElements, serializeSelection, pasteSelection} from '../features/screens/editing.mjs';
const scene = () => createScene('p','monitoring','监控图元');
const binding = {pointId:'point',nodeId:'node',property:'state',unit:'',decimals:1,states:[]};
const current = {availability:'current',point:{value:{kind:'singlePoint',value:true},quality:{validity:'good',freshness:'fresh',test:false,substituted:false},sourceTime:{seconds:'1',nanoseconds:123456789},receivedTime:{seconds:'2',nanoseconds:987654321}}};
test('all twenty original monitoring kinds agree with the schema and create independent valid static instances',()=>{
 const schema=JSON.parse(fs.readFileSync(new URL('../../contracts/screens/v1/scene.schema.json',import.meta.url)));
 assert.equal(monitoringSymbols.length,20);assert.equal(new Set(monitoringSymbols.map(s=>s.kind)).size,20);
 const s=scene();s.elements=monitoringSymbols.map(symbol=>createElement(symbol.kind));
 assert.deepEqual(validateScene(s),[]);assert.deepEqual(collectBindings(s),[]);
 for(const symbol of monitoringSymbols){assert.ok(kinds.some(k=>k.kind===symbol.kind));assert.ok(schema.properties.elements.items.properties.kind.enum.includes(symbol.kind));
  const a=createElement(symbol.kind),b=createElement(symbol.kind);assert.notEqual(a.id,b.id);assert.equal(a.binding,undefined);assert.equal(symbol.origin,'original-svg');
  if(a.range){a.range.minimum=-999;assert.notEqual(b.range.minimum,-999);}
 }
});
test('kind-specific parameters are mandatory, bounded and cannot be attached to other kinds',()=>{
 for(const [kind,field] of [['flowLine','flow'],['arc','arc'],['roundRectangle','cornerRadius'],['polygon','points'],['thermometer','range'],['liquidLevel','range'],['dialGauge','range'],['comparisonColumn','range']]){
  const e=createElement(kind);delete e[field];assert.ok(validateScene({...scene(),elements:[e]}).length,kind);
  const wrong={...createElement('rectangle'),[field]:createElement(kind)[field]};assert.ok(validateScene({...scene(),elements:[wrong]}).length,field);
 }
 for(const [kind,field,values] of [['flowLine','flow',[{mode:'script',animated:true},{mode:'value',animated:'yes'},{mode:'value',animated:true,url:'x'}]],['arc','arc',[{startAngle:0,spanAngle:0},{startAngle:-1,spanAngle:30},{startAngle:0,spanAngle:361},{startAngle:0,spanAngle:30,script:'x'}]],['roundRectangle','cornerRadius',[-1,51,Infinity,'12']]]){
  for(const value of values)assert.ok(validateScene({...scene(),elements:[{...createElement(kind),[field]:value}]}).length,kind);
 }
 for(const field of ['svg','url','script','control','alarmRule','z','model'])assert.ok(validateScene({...scene(),elements:[{...createElement('dialGauge'),[field]:'x'}]}).length,field);
});
test('meter zones must be ordered within the declared finite range',()=>{
 for(const kind of ['thermometer','liquidLevel','dialGauge']){
  const e=createElement(kind);for(const zones of [{warning:50,danger:50},{warning:70,danger:60},{warning:-1e13,danger:90},{warning:50,danger:Infinity},{warning:50,danger:1e13},{warning:50,danger:90,action:'x'}]){
   assert.ok(validateScene({...scene(),elements:[{...e,zones}]}).length,kind);
  }
  const minimum=e.range.minimum,maximum=e.range.maximum;
  assert.deepEqual(validateScene({...scene(),elements:[{...e,zones:{warning:minimum,danger:maximum}}]}),[]);
 }
});
test('polygon point count and dimensions are strict and equality resizing preserves proportions',()=>{
 const polygon=createElement('polygon'),reference={...createElement('rectangle'),width:320,height:180};
 for(const points of [polygon.points.slice(0,2),Array.from({length:65},()=>({x:0,y:0})),[{x:0,y:0},{x:polygon.width+1,y:1},{x:1,y:1}],[{x:0,y:0},{x:1,y:1},{x:1,y:-1}],[{x:0,y:0},{x:1,y:1},{x:1,y:1,script:'x'}]])assert.ok(validateScene({...scene(),elements:[{...polygon,points}]}).length);
 const s={...scene(),elements:[reference,{...polygon,x:400}]};const resized=arrangeElements(s,[reference.id,polygon.id],'size');const p=resized.elements[1];
 assert.equal(p.width,320);assert.equal(p.height,180);assert.deepEqual(p.points,polygon.points.map(p=>({x:p.x*2,y:p.y*2})));assert.deepEqual(validateScene(resized),[]);
 const previousWidth=4469.195429698479,newWidth=8157.50432785681;
 const fractional={...polygon,width:previousWidth,points:[{x:0,y:0},{x:previousWidth,y:0},{x:previousWidth,y:90}]};
 const decimalScene={...scene(),elements:[{...reference,width:newWidth},{...fractional,x:20000}]};
 const decimalResult=arrangeElements(decimalScene,[reference.id,polygon.id],'width');
 assert.equal(decimalResult.elements[1].points[1].x,decimalResult.elements[1].width);
 assert.deepEqual(validateScene(decimalResult),[]);

});
test('every new type survives component capture and independent instance with all display settings intact',()=>{
 for(const symbol of monitoringSymbols){const e={...createElement(symbol.kind),binding:{...binding,property:symbol.bindingProperty},linkScreenId:'other',bindingSlot:{key:'slot',label:'量测',property:symbol.bindingProperty,unit:'',decimals:1}};
  const s={...scene(),elements:[e]};const component=captureComponent(s,[e.id],symbol.label);assert.deepEqual(validateComponent(component),[],symbol.kind);
  const captured=component.elements[0];for(const key of ['flow','range','zones','arc','cornerRadius','points'])assert.deepEqual(captured[key],e[key],symbol.kind+key);
  assert.equal(captured.binding,undefined);assert.equal(captured.linkScreenId,undefined);
  const result=instantiateComponent({...s,componentTemplates:[component]},component,500,200);assert.deepEqual(validateScene(result),[]);assert.equal(result.elements[1].binding,undefined);
 }
});
test('cross-project copy strips point identities but preserves bounded monitoring settings',()=>{
 const s=scene();s.elements=monitoringSymbols.map(symbol=>({...createElement(symbol.kind),groupId:'all',binding:{...binding,property:symbol.bindingProperty}}));
 const snippet=serializeSelection(s,[s.elements[0].id]);const result=pasteSelection(createScene('other','other','另一工程'),snippet,100,100).scene;
 assert.deepEqual(validateScene(result),[]);assert.deepEqual(collectBindings(result),[]);assert.equal(result.elements.length,20);
 for(const e of result.elements)for(const key of ['flow','range','zones','arc','cornerRadius','points'])assert.deepEqual(e[key],s.elements.find(o=>o.kind===e.kind)[key]);
});
test('new generic states keep source semantics, explicit mappings, quality and both nanosecond timestamps',()=>{
 for(const symbol of monitoringSymbols){const e={...createElement(symbol.kind),binding};let d=displayState(e,current,true);
  assert.equal(d.text,'true',symbol.kind);assert.equal(d.color,e.stroke);assert.deepEqual(d.sourceTime,current.point.sourceTime);assert.deepEqual(d.receivedTime,current.point.receivedTime);
  assert.equal(displayState(e,current,false).status,'unknown');
  const mapped={...e,binding:{...binding,states:[{value:'true',label:'挂牌',color:'#22c55e'}]}};assert.equal(displayState(mapped,current,true).text,'挂牌');
  const bad={...current,point:{...current.point,quality:{...current.point.quality,validity:'bad'}}};assert.equal(displayState(mapped,bad,true).color,'#64748b');
 }
});
