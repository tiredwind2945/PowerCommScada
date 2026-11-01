import test from 'node:test';
import assert from 'node:assert/strict';
import {runtimeSelectedPoints} from '../features/forwarding/runtime-selection.mjs';
const points=[
 {pointId:'a',sources:[{nodeId:'n1',channelId:'same'}]},
 {pointId:'b',sources:[{nodeId:'n2',channelId:'same'}]},
 {pointId:'c',sources:[{nodeId:'n1',channelId:'other'}]},
];
test('input selection distinguishes identical channel IDs on different nodes',()=>{
 assert.deepEqual(runtimeSelectedPoints(points,{revisionId:'r',nodeId:'n1',channelId:'same'},'r').map(p=>p.pointId),['a']);
});
test('output selection intersects mappings with authorization and retains shared sources',()=>{
 assert.deepEqual(runtimeSelectedPoints(points,{revisionId:'r',destinationId:'out',pointIds:['a','c','unauthorized','a']},'r').map(p=>p.pointId),['a','c']);
});
test('changed revision fails closed and clearing selection restores authorized directory',()=>{
 assert.deepEqual(runtimeSelectedPoints(points,{revisionId:'old',nodeId:'n1',channelId:'same'},'new'),[]);
 assert.equal(runtimeSelectedPoints(points,null,'new'),points);
 assert.deepEqual(runtimeSelectedPoints(points,{revisionId:'r',destinationId:'out',pointIds:[]},'r'),[]);
});
