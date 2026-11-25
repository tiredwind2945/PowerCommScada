import test from 'node:test';
import assert from 'node:assert/strict';
import {createDestination,validateConfiguration,emptyConfiguration} from '../features/forwarding/model.mjs';
import {withIec104Ranges,rangePreview} from '../features/forwarding/iec104-ranges.mjs';
const range={rangeId:'range',destinationId:'output',sourceChannelId:'source',sourceTypeId:1,firstInputIoa:1,lastInputIoa:100000,firstOutputIoa:1,outputTypeId:1,enabled:true};
function config(){const c=emptyConfiguration('project');const d=createDestination();d.destinationId='output';c.destinations=[d];return withIec104Ranges(c,[range]);}
test('range schema roundtrip, disabled address reservations and budgets',()=>{
 const c=config();assert.deepEqual(validateConfiguration(c),[]);
 assert.equal(withIec104Ranges(c,[]).schemaVersion,2);assert.deepEqual(withIec104Ranges(c,[]).iec104Ranges,[]);
 for(const patch of [{lastInputIoa:200001},{firstOutputIoa:16777215},{outputTypeId:13},{sourceTypeId:45}])assert.ok(validateConfiguration(withIec104Ranges(c,[{...range,...patch}])).length);
 assert.deepEqual(validateConfiguration(withIec104Ranges(c,[{...range,lastInputIoa:200000}])),[]);
 const a={...range,lastInputIoa:100};const b={...a,rangeId:'second',enabled:false};
 assert.ok(validateConfiguration(withIec104Ranges(c,[a,b])).length);
 assert.deepEqual(validateConfiguration(withIec104Ranges(c,[a,{...b,sourceChannelId:'other',firstOutputIoa:101}])),[]);
 assert.ok(validateConfiguration({...c,iec104Ranges:[null]}).length);
});
test('preview expands actual source rows only and caps response at 100',()=>{
 const points=Array.from({length:101},(_,i)=>({id:`point-${i}`,name:`Point ${i}`,inputs:[{channelId:'source',typeId:1,ioa:i+1}]}));
 const rows=rangePreview([range],points,'output');assert.equal(rows.length,100);assert.equal(rows.at(-1).outputIoa,100);
 assert.deepEqual(rangePreview([range],points,'another'),[]);
 assert.deepEqual(rangePreview([{...range,sourceTypeId:13}],points,'output'),[]);
 assert.equal(rangePreview([{...range,firstInputIoa:90,firstOutputIoa:500}],points,'output')[0].outputIoa,500);
});
