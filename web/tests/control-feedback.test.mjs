import test from 'node:test';import assert from 'node:assert/strict';
import {validateTarget} from '../features/control/model.mjs';
const t={targetId:'t',equipmentId:'fan',nodeId:'n',pointId:'p',targetBindingId:'b',configRevision:'r',sourceGeneration:'1',enabled:true,executionMode:'simulation',action:'start',parameterType:'none',minimum:'',maximum:'',approvalRequired:true};
const f={pointId:'feedback',bindingId:'feedback-binding',sourceGeneration:'1',expectedValue:true,timeoutMillis:5000};
test('independent feedback requires distinct source, explicit boolean and bounded deadline',()=>{
 assert.deepEqual(validateTarget({...t,feedback:f}),[]);
 for(const feedback of [null,{...f,pointId:'p'},{...f,bindingId:'b'},{...f,expectedValue:'true'},{...f,timeoutMillis:99},{...f,timeoutMillis:30001},{...f,extra:true}])assert.ok(validateTarget({...t,feedback}).length);
 assert.ok(validateTarget({...t,equipmentId:'',feedback:f}).length);
});
