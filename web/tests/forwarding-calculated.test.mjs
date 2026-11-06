import test from 'node:test';import assert from 'node:assert/strict';
import {createDestination,createMapping,sourceEligibility,validateConfiguration} from '../features/forwarding/model.mjs';
test('calculated sources require explicit node and never forge a source binding',()=>{
 const point={id:'calc',name:'calc',type:'analog',unit:'kV',sourceKind:'calculated',valueType:'int64',sourceStatus:'active',inputs:[]};
 assert.equal(sourceEligibility(point).eligible,false);assert.deepEqual(sourceEligibility(point,'node'),{eligible:true,nodeId:'node',sourceKind:'calculated'});assert.equal(sourceEligibility({...point,inputs:[{enabled:true}]},'node').eligible,false);
 const destination=createDestination('udpSender','node'),mapping=createMapping(destination,point);assert.equal(mapping.sourceKind,'calculated');assert.equal(mapping.channelId,undefined);assert.equal(mapping.bindingId,undefined);assert.deepEqual(validateConfiguration({schemaVersion:2,projectId:'p',destinations:[destination],mappings:[mapping],iec104Ranges:[]}),[]);
 const integer=createMapping(createDestination('iec104Server','node'),point);assert.equal(integer.iec104Address.typeId,35);assert.equal(integer.enabled,false);
});
