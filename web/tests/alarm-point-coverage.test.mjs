import test from 'node:test';
import assert from 'node:assert/strict';
import {createRule,validateState,stateLabel} from '../features/alarms/model.mjs';
const rule={...createRule('project','revision'),nodeId:'node',ruleId:'rule',ruleVersion:'v1',pointId:'point',bindingId:'binding',channelId:'channel'};
const identity={projectId:'project',nodeId:'node',instanceId:'instance',configRevision:'revision',streamId:'stream'};
const initial=()=>({rowVersion:'1',synchronized:false,active:false,acknowledged:false,indeterminate:true,occurrenceId:'',
  acknowledgedBy:'',acknowledgementId:'',acknowledgedTime:null,identity,lastSequence:'9',lastPoint:null,pendingActive:null,pendingSince:null,
  coverageEvidence:{schemaVersion:1,identity,sessionEpoch:'1',sequence:'9',snapshotId:'snapshot',catalogSha256:'a'.repeat(64),pointIds:['point']}});
test('missing coverage is indeterminate without an invented sample',()=>{
  assert.equal(validateState(initial(),rule),true);
  assert.match(stateLabel(initial()),/输入不可判定/);assert.doesNotMatch(stateLabel(initial()),/正常|已恢复/);
  for(const patch of [{synchronized:true},{indeterminate:false},{active:true},{pendingActive:true},{rowVersion:'0'}])
    assert.equal(validateState({...initial(),...patch},rule),false);
});
test('coverage rejects wrong identity, duplicate sources, unknown fields and invalid versions',()=>{
  for(const patch of [{schemaVersion:2},{sessionEpoch:'0'},{sequence:'18446744073709551615'},{catalogSha256:'A'.repeat(64)},
    {pointIds:[]},{pointIds:['other']},{pointIds:['point','point']},{pointIds:['z','a']},{pointIds:Array.from({length:129},(_,i)=>`point-${i}`)},
    {identity:{...identity,configRevision:'old'}},{extra:true}]){
    const value=initial();value.coverageEvidence={...value.coverageEvidence,...patch};assert.equal(validateState(value,rule),false);
  }
});
test('coverage retains a real old sample and acknowledged occurrence',()=>{
  const value=initial();value.active=true;value.acknowledged=true;value.occurrenceId='occurrence';
  value.acknowledgedBy='operator';value.acknowledgementId='ack';value.acknowledgedTime={seconds:'99',nanos:0};
  value.lastPoint={pointId:'point',bindingId:'binding',channelId:'channel',sourceGeneration:'3',value:{kind:'singlePoint',value:true},
    quality:{validity:'bad',freshness:'fresh',test:false,substituted:false,raw:null},sourceTime:null,receivedTime:{seconds:'98',nanos:0}};
  assert.equal(validateState(value,rule),true);
  assert.equal(validateState({...value,lastPoint:{...value.lastPoint,bindingId:'other'}},rule),false);
});
