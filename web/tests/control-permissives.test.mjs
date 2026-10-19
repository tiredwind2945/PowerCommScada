import test from 'node:test';
import assert from 'node:assert/strict';
import {validateTarget,validateTargetSet} from '../features/control/model.mjs';
const target={targetId:'t',equipmentId:'fan',nodeId:'n',pointId:'p',targetBindingId:'b',configRevision:'r',sourceGeneration:'1',enabled:true,executionMode:'simulation',action:'start',parameterType:'none',minimum:'',maximum:'',approvalRequired:true};
const remote={role:'remote',pointId:'remote',bindingId:'remote-binding',sourceGeneration:'1',expectedValue:true};
test('permissives retain explicit false polarity and legacy targets',()=>{
 assert.deepEqual(validateTarget(target),[]);
 assert.deepEqual(validateTarget({...target,permissives:[remote,{...remote,role:'maintenance',pointId:'maintenance',expectedValue:false}]}),[]);
 const set={schemaVersion:1,projectId:'project',revisionId:'r',rowVersion:'1',revisionRowVersion:'2',targets:[{...target,permissives:[remote]}]};
 assert.equal(validateTargetSet(set,'project','r'),true);
});
test('permissives reject unknown fields, string booleans, duplicate identities and missing equipment',()=>{
 for(const permissives of [null,[{...remote,expectedValue:'true'}],[{...remote,sourceGeneration:'0'}],[{...remote,approved:true}],[remote,remote],[remote,{...remote,role:'fault'}],[{...remote,role:'expression'}]])assert.ok(validateTarget({...target,permissives}).length);
 assert.ok(validateTarget({...target,equipmentId:'',permissives:[remote]}).length);
});
