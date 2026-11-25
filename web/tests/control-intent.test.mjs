import test from 'node:test';
import assert from 'node:assert/strict';
import {auxiliaryControlAction,controlIntentTargets,intentTargetSelection,publishedLightingScenes,lightingBatchScenes} from '../features/control/intent.mjs';
const scope={projectId:'p',revisionId:'r'};
const target=(id,equipmentId,action)=>({targetId:id,equipmentId,action,configRevision:'r',parameterType:'none'});
test('auxiliary buttons select the semantic action without deriving a command IOA or protocol level',()=>{
 assert.equal(auxiliaryControlAction('light','on'),'close');assert.equal(auxiliaryControlAction('light','off'),'open');
 assert.equal(auxiliaryControlAction('door','on'),'open');assert.equal(auxiliaryControlAction('door','off'),'close');
 assert.equal(auxiliaryControlAction('air','on'),'start');assert.equal(auxiliaryControlAction('pump','off'),'stop');
 assert.equal(auxiliaryControlAction('air','adjust'),'setpoint');
 for(const [type,value] of [['sensor','on'],['light','adjust'],['air',true],['door','unknown']])assert.equal(auxiliaryControlAction(type,value),'');
});
test('intent never falls back to another device, opposite action or stale project revision',()=>{
 const intent={...scope,equipmentId:'light',action:'close'},targets=[target('off','light','open'),target('on','light','close'),target('other','other','close'),{...target('stale','light','close'),configRevision:'old'}];
 assert.deepEqual(controlIntentTargets(targets,intent,scope).map(t=>t.targetId),['on']);
 for(const input of [{...intent,projectId:'other'},{...intent,revisionId:'other'},{...intent,equipmentId:''},{...intent,action:'mode'}])assert.deepEqual(controlIntentTargets(targets,input,scope),[]);
 assert.equal(intentTargetSelection([targets[1]],'off',intent),'on');
 assert.equal(intentTargetSelection([targets[1],{...targets[1],targetId:'ambiguous'}],'',intent),'');
 assert.equal(intentTargetSelection([], 'off',intent),'');
});
test('published lighting scopes reject mixed devices, parameter writes and automatic scenes',()=>{
 const targets=[target('on-a','a','close'),target('on-b','b','close'),target('off-a','a','open'),target('fan','fan','start'),{...target('param','a','setpoint'),parameterType:'int64'}];
 const scene=(id,ids,changes={})=>({sceneId:id,enabled:true,steps:ids.map(targetId=>({targetId,parameter:{type:'none',value:''}})),...changes});
 const scenes=[scene('both',['on-a','on-b']),scene('one',['on-a']),scene('mixed',['on-a','fan']),scene('auto',['on-a'],{trigger:{}}),scene('param',['param']),scene('unknown',['unknown']),scene('disabled',['on-a','on-b'],{enabled:false}),scene('repeated',['on-a','on-a'])];
 const page={targetSet:{targets,scenes}};
 assert.deepEqual(publishedLightingScenes(page,['a','b']).map(s=>s.sceneId),['both','one','disabled']);
 assert.deepEqual(lightingBatchScenes(page,['a','b'],'close').map(s=>s.sceneId),['both']);
 assert.deepEqual(lightingBatchScenes(page,['a','b'],'open'),[]);
 assert.deepEqual(lightingBatchScenes(page,['a','b','c'],'close'),[]);
 assert.deepEqual(lightingBatchScenes(page,[],'close'),[]);
 assert.deepEqual(lightingBatchScenes(page,['a','a'],'close'),[]);
 assert.deepEqual(publishedLightingScenes(page,['a']).map(s=>s.sceneId),['one']);
});
