import test from 'node:test';import assert from 'node:assert/strict';
import {createCalculatedAlarmRule,resolveCalculatedAlarmSources} from '../features/alarms/calculated-source.mjs';
import {chooseGuidedKind} from '../features/alarms/source.mjs';
import {validateRule,ruleSchemaVersion,withSeverity,sameAlarmRule,ordinaryCombinationSource} from '../features/alarms/model.mjs';
import {createAlarmClient} from '../features/alarms/client.mjs';
const context={projectId:'project',revisionId:'draft',csrfToken:'csrf'};
const source={calculated:true,pointId:'calculated',valueType:'float64',definitionSha256:'a'.repeat(64),dependencies:['raw'],kinds:['analogHigh','analogLow']};
function rule(){return chooseGuidedKind(createCalculatedAlarmRule(context,source,'alarm'),'analogHigh');}
test('schema10 ordinary calculated rule has no protocol source and preserves digest and dependency equality',()=>{
 const value={...rule(),threshold:10};assert.deepEqual(validateRule(value),[]);assert.equal(ruleSchemaVersion(value),10);assert.equal(value.nodeId,undefined);assert.equal(value.bindingId,undefined);assert.equal(value.channelId,undefined);assert.equal(withSeverity(value,'major').schemaVersion,10);assert.equal(ordinaryCombinationSource(value),false);assert.equal(sameAlarmRule(value,structuredClone(value)),true);
 for(const patch of [{nodeId:'fake'},{activationDelayMillis:1},{recoveryDelayMillis:1},{kind:'qualityAbnormal'},{kind:'compound'},{definitionSha256:'b'},{dependencies:['raw','raw']},{dependencies:['calculated']},{dependencies:[]}])assert.notDeepEqual(validateRule({...value,...patch}),[]);
});
test('calculated metadata comes from frozen draft and protected preview; stale or incomplete closure rejects',async()=>{
 const config={schemaVersion:1,projectId:'project',revisionId:'draft',definitions:[{pointId:'calculated',valueType:'float64',unit:'V',inputs:[{pointId:'raw',nodeId:'node',valueType:'float64',unit:'V',maxAgeMillis:1000}],maxSkewMillis:1,expression:{op:'ref',pointId:'raw'}}]};
 const preview={schemaVersion:1,preview:true,projectId:'project',draftRevisionId:'draft',results:[{sourceKind:'calculated',projectId:'project',configRevision:'draft',pointId:'calculated',definitionSha256:'a'.repeat(64),dependencies:['calculated','raw']}]};
 const client={draft:async()=>({revisionRowVersion:'7',configuration:config}),preview:async()=>preview};const sources=await resolveCalculatedAlarmSources(context,'7',null,client);assert.deepEqual(sources[0].dependencies,['raw']);assert.deepEqual(sources[0].kinds,['analogHigh','analogLow']);await assert.rejects(resolveCalculatedAlarmSources(context,'8',null,client),/版本/);preview.results[0].dependencies=['calculated','invented'];await assert.rejects(resolveCalculatedAlarmSources(context,'7',null,client),/闭包/);
});
test('alarm client roundtrips schema10 without fake acquisition identities',async()=>{
 const value={...rule(),threshold:10};let sent;const client=createAlarmClient(context,async(_url,request)=>{sent=JSON.parse(request.body);return new Response(JSON.stringify({schemaVersion:1,projectId:'project',revisionId:'draft',revisionRowVersion:'8',record:{rowVersion:'1',enabled:false,rule:structuredClone(value)}}),{status:200,headers:{'Content-Type':'application/json'}});});await client.save(value,false,'0','7');assert.deepEqual(sent.rule,value);assert.equal(Object.hasOwn(sent.rule,'nodeId'),false);
});
test('first-publication alarm metadata uses saved typed proof without touching current runtime values',async()=>{
 const config={schemaVersion:1,projectId:'project',revisionId:'draft',definitions:[{pointId:'calculated',valueType:'float64',unit:'V',inputs:[{pointId:'raw',nodeId:'node',valueType:'float64',unit:'V',maxAgeMillis:1000}],maxSkewMillis:1,expression:{op:'ref',pointId:'raw'}}]};
 const draft={revisionRowVersion:'7',configuration:config,metadataBasis:'savedDraftDefinition',definitionMetadata:[{sourceKind:'calculated',projectId:'project',configRevision:'draft',pointId:'calculated',definitionSha256:'a'.repeat(64),dependencies:['raw']}]};
 let previews=0;const client={draft:async()=>draft,preview:async()=>{++previews;throw Error('current graph is not published');}};
 const result=await resolveCalculatedAlarmSources(context,'7',null,client);assert.equal(result[0].pointId,'calculated');assert.equal(previews,0);
 draft.definitionMetadata[0].dependencies=['invented'];await assert.rejects(()=>resolveCalculatedAlarmSources(context,'7',null,client),/闭包/);assert.equal(previews,0);
});
import {validateState,validCalculatedAlarmTransition} from '../features/alarms/model.mjs';
const at={seconds:'10',nanos:0},quality={validity:'good',freshness:'fresh',test:false,substituted:false,raw:null};
function evidence(){return {schemaVersion:1,sourceKind:'calculated',projectId:'project',configRevision:'draft',pointId:'calculated',definitionSha256:'a'.repeat(64),executionId:'execution',sequence:'1',availability:'current',value:{kind:'float64',value:11},quality,sourceTime:null,calculatedAt:at,dependencies:['raw'],evidence:[],errorCode:''};}
test('calculated alarm state and transitions preserve independent evidence and reject fake protocol identity',()=>{
 const r={...rule(),threshold:10};const e=evidence(),state={sourceKind:'calculated',rowVersion:'1',synchronized:true,active:true,acknowledged:false,indeterminate:false,occurrenceId:'occurrence',acknowledgedBy:'',acknowledgementId:'',acknowledgedTime:null,lastSequence:'1',calculationEvidence:e};assert.equal(validateState(state,r),true);assert.equal(validateState({...state,identity:{nodeId:'fake'}},r),false);assert.equal(validateState({...state,calculationEvidence:{...e,definitionSha256:'b'.repeat(64)}},r),false);
 const bad={...e,availability:'unavailable',value:null,quality:{...quality,validity:'bad',freshness:'unknown'},errorCode:'CALCULATION_INPUT_STALE'};assert.equal(validateState({...state,synchronized:false,indeterminate:true,calculationEvidence:bad},r),true);assert.equal(validateState({...state,calculationEvidence:bad},r),false);
 const transition={sourceKind:'calculated',transitionId:'transition',occurrenceId:'occurrence',projectId:'project',ruleId:'alarm',ruleVersion:'v1',configRevision:'draft',pointId:'calculated',kind:'activated',inputId:'calculated-live',operatorId:'',sequence:'1',processedTime:at,calculationEvidence:e};assert.equal(validCalculatedAlarmTransition(transition,r),true);assert.equal(validCalculatedAlarmTransition({...transition,identity:{nodeId:'fake'}},r),false);assert.equal(validCalculatedAlarmTransition({...transition,calculationEvidence:bad},r),false);
});
import {normalizeAlarmHistoryQuery,validateAlarmHistoryPage} from '../features/alarms/model.mjs';
test('calculated retained history validates frozen evidence and uses calculation time for received basis',()=>{
 const r={...rule(),threshold:10},t={sourceKind:'calculated',transitionId:'t',occurrenceId:'o',projectId:'project',ruleId:'alarm',ruleVersion:'v1',configRevision:'draft',pointId:'calculated',kind:'activated',inputId:'calculated-live',operatorId:'',sequence:'1',processedTime:{seconds:'15',nanos:0},calculationEvidence:evidence()};
 const query=normalizeAlarmHistoryQuery({pointId:'calculated',from:{seconds:'9',nanos:0},through:{seconds:'11',nanos:0},timeBasis:'received',afterOrdinal:'0',limit:100}),{pointId,...filters}=query;
 const page={schemaVersion:1,projectId:'project',pointId,filters,events:[{ordinal:'1',rule:r,transition:t}],scannedCount:1,scannedThroughOrdinal:'1',nextAfterOrdinal:null,ordering:'ordinal'};assert.equal(validateAlarmHistoryPage(page,'project',query),true);const bad=structuredClone(page);bad.events[0].transition.calculationEvidence.definitionSha256='b'.repeat(64);assert.equal(validateAlarmHistoryPage(bad,'project',query),false);
 const processed={...query,timeBasis:'processed'};page.filters={...filters,timeBasis:'processed'};assert.equal(validateAlarmHistoryPage(page,'project',processed),false);
});
