import test from 'node:test';
import assert from 'node:assert/strict';
import {matchCollectorMeasurements} from '../features/screens/collector-match.mjs';

const row={key:'d1',code:'A01',bindings:{},notApplicable:[]};
const point={id:'p1',name:'测试站 A01 电压',type:'analog',unit:'kV'};
const authorized={pointId:'p1',nodes:['node-1']};
test('binds a unique exact typed measurement with one authorized source',()=>{
 const result=matchCollectorMeasurements('测试站',[row],[point],[authorized]);
 assert.equal(result.matched,1);assert.deepEqual(result.added,[['d1','voltage']]);
 assert.equal(result.rows[0].bindings.voltage.pointId,'p1');assert.equal(result.rows[0].bindings.voltage.nodeId,'node-1');
 assert.deepEqual(row.bindings,{});
});
test('does not guess across stations, units, types, nodes, duplicate names or device numbers',()=>{
 const match=(rows,points,nodes)=>matchCollectorMeasurements('测试站',rows,points,nodes).matched;
 assert.equal(match([row],[{...point,name:'别站 A01 电压'}],[authorized]),0);
 assert.equal(match([row],[{...point,type:'single_point'}],[authorized]),0);
 assert.equal(match([row],[{...point,unit:'V'}],[authorized]),0);
 assert.equal(match([row],[point],[{...authorized,nodes:['n1','n2']}]),0);
 assert.equal(match([row],[point,{...point,id:'p2'}],[authorized,{pointId:'p2',nodes:['n1']}]),0);
 assert.equal(match([row,{...row,key:'d2'}],[point],[authorized]),0);
 assert.equal(match([{...row,code:'设备1',codeNeedsConfirmation:true}],[{...point,name:'测试站设备1电压'}],[authorized]),0);
 assert.equal(match([{...row,notApplicable:['voltage']}],[point],[authorized]),0);
});
