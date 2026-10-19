import test from 'node:test';
import assert from 'node:assert/strict';
import {auxiliaryPointIds} from '../features/auxiliary/point-budget.mjs';
test('station health includes later equipment and every slot; device detail retains its 32-slot page',()=>{
 const devices=Array.from({length:253},(_,i)=>({readings:[{pointId:'point-'+i},{pointId:'other-'+i}]}));
 for(let i=0;i<35;i++)devices[i].readings.push({pointId:'extra-'+i});
 devices[252].readings.push(...Array.from({length:40},(_,i)=>({pointId:'late-'+i})));
 const ids=auxiliaryPointIds(devices);assert.equal(ids.length,581);assert.ok(ids.includes('point-252'));assert.ok(ids.includes('late-39'));
 assert.equal(auxiliaryPointIds([devices[252]],{drawer:true}).length,32);
 assert.deepEqual(auxiliaryPointIds([devices[252]],{drawer:true,slotPage:1}),devices[252].readings.slice(32).map(r=>r.pointId));
 assert.deepEqual(auxiliaryPointIds([{readings:[{pointId:'p'},{pointId:'p'},{pointId:''}]}]),['p']);
});
test('specialized roles stay subscribed outside the raw slot page without widening to related devices',()=>{
 const device={readings:Array.from({length:100},(_,i)=>({pointId:'p'+i})),specialized:{roles:[{configured:true,pointId:'p90'},{configured:true,pointId:'p1'},{configured:false,pointId:'ignored'}],related:[{id:'camera',pointId:'foreign'}]}};
 const first=auxiliaryPointIds([device],{drawer:true});assert.equal(first.length,33);assert.ok(first.includes('p90'));assert.ok(!first.includes('p32'));assert.ok(!first.includes('ignored'));assert.ok(!first.includes('foreign'));
 const second=auxiliaryPointIds([device],{drawer:true,slotPage:2});assert.equal(second.length,33);assert.ok(second.includes('p1'));assert.ok(second.includes('p90'));
});
