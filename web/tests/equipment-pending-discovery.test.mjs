import test from 'node:test';
import assert from 'node:assert/strict';
import {persistPendingEquipmentOperation,findPendingEquipmentOperations} from '../features/equipment/pending.mjs';

function storage(){const m=new Map();return {get length(){return m.size;},key:i=>[...m.keys()][i],getItem:k=>m.get(k)||null,setItem:(k,v)=>m.set(k,v),removeItem:k=>m.delete(k)};}
test('discovers pending equipment writes only for the signed-in user and selected project',()=>{
 const s=storage(),scope={actorUserId:'actor',projectId:'project',revisionId:'draft'};
 assert.equal(persistPendingEquipmentOperation(scope,'op-1',s),true);
 assert.equal(persistPendingEquipmentOperation({...scope,revisionId:'other'},'op-2',s),true);
 assert.equal(findPendingEquipmentOperations(scope,s).length,2);
 assert.deepEqual(findPendingEquipmentOperations({...scope,actorUserId:'another'},s),[]);
 assert.deepEqual(findPendingEquipmentOperations({...scope,projectId:'other'},s),[]);
 s.setItem('powercomm.equipment.pending:'+JSON.stringify(['actor','project','draft']),'corrupt');
 assert.equal(findPendingEquipmentOperations(scope,s).find(v=>v.revisionId==='draft').intent.invalid,true);
});
