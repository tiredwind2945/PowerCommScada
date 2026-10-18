import test from 'node:test';import assert from 'node:assert/strict';
import {validateScenes,validateTargetSet,sceneCommandId} from '../features/control/model.mjs';
const target={targetId:'t',equipmentId:'fan',nodeId:'n',pointId:'p',targetBindingId:'b',configRevision:'r',sourceGeneration:'1',enabled:true,executionMode:'simulation',action:'start',parameterType:'none',minimum:'',maximum:'',approvalRequired:true};
const scene={sceneId:'ventilation',name:'通风',enabled:true,steps:[{targetId:'t',parameter:{type:'none',value:''}}]};
test('specified scene validates enabled equipment whitelist typed parameters and bounded sequence',()=>{
 assert.equal(validateScenes([scene],[target]),true);
 for(const t of [{...target,enabled:false},{...target,equipmentId:''}])assert.equal(validateScenes([scene],[t]),false);
 assert.equal(validateScenes([{...scene,steps:[...scene.steps,...scene.steps]}],[target]),false);
 assert.equal(validateScenes([{...scene,steps:[{targetId:'other',parameter:{type:'none',value:''}}]}],[target]),false);
 assert.equal(validateScenes([{...scene,name:'\x00'}],[target]),false);
 assert.equal(validateScenes([{...scene,steps:[{targetId:'t',parameter:{type:'none',value:'true'}}]}],[target]),false);
});
test('scene field is optional for legacy configuration and exact run identity binds each step',()=>{
 const set={schemaVersion:1,projectId:'project',revisionId:'r',rowVersion:'1',revisionRowVersion:'1',targets:[target]};
 assert.equal(validateTargetSet(set,'project','r'),true);assert.equal(validateTargetSet({...set,scenes:[scene]},'project','r'),true);assert.equal(validateTargetSet({...set,scenes:null},'project','r'),false);
 assert.equal(sceneCommandId('ventilation','a'.repeat(32),0),`s.ventilation.${'a'.repeat(32)}.0`);
 assert.equal(sceneCommandId('a.b','a'.repeat(32),0),'');assert.equal(sceneCommandId('ventilation','a'.repeat(32),8),'');
});
test('automatic scenes require explicit system trigger and approval-free targets',()=>{
 const trigger={kind:'pointBoolean',systemId:'rules',nodeId:'n',pointId:'p',bindingId:'b',ruleId:'',value:'true'};
 const automatic={...scene,trigger},allowed={...target,approvalRequired:false};
 assert.equal(validateScenes([automatic],[target]),false);assert.equal(validateScenes([automatic],[allowed]),true);
 for(const patch of [{kind:'script'},{systemId:''},{value:'1'},{ruleId:'unexpected'}])assert.equal(validateScenes([{...automatic,trigger:{...trigger,...patch}}],[allowed]),false);
 assert.equal(validateScenes([{...automatic,trigger:{...trigger,kind:'pointHigh',value:'9007199254740993'}}],[allowed]),true);
 assert.equal(validateScenes([{...automatic,trigger:{...trigger,kind:'alarmActivated',ruleId:'alarm',value:''}}],[allowed]),true);
 assert.equal(validateScenes([{...automatic,enabled:false,trigger:{...trigger,nodeId:''}}],[allowed]),true);
});
