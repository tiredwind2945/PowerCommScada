import test from 'node:test';
import assert from 'node:assert/strict';
import {createControlClient} from '../features/control/client.mjs';
import {canApproveRelease,canRequestReleaseReview,releaseReviewRequest,validateReleaseOperation} from '../features/control/release-model.mjs';
const context={projectId:'project',csrfToken:'csrf',actorUserId:'requester'};
const operation={schemaVersion:1,projectId:'project',operationId:'release',commandId:'command',rowVersion:'9007199254740993',reviewVersion:'9007199254740995',status:'awaiting_approval',requestedBy:'requester',approvedBy:'',deadline:'2026-10-23T10:02:00.000Z',verificationMethod:'on_site_check',observedState:'风机已停止',evidenceReference:'inspection:23',reason:'现场核对后申请解除',reasonCode:'',availableActions:['control.read','control.release.approve']};
const request={schemaVersion:1,projectId:'project',operationId:'release',commandId:'command',expectedCommandRowVersion:'9007199254740993',verificationMethod:operation.verificationMethod,observedState:operation.observedState,evidenceReference:operation.evidenceReference,reason:operation.reason};
const response=(body,status=200)=>new Response(JSON.stringify(body),{status});
test('release requires a second identity, current permission and the 120-second review deadline',()=>{
 const now=Date.parse('2026-10-23T10:00:00.000Z');assert.equal(validateReleaseOperation(operation,'project','release'),true);assert.equal(canApproveRelease(operation,'reviewer',now),true);
 for(const [value,actor,time] of [[operation,'requester',now],[operation,'reviewer',Date.parse(operation.deadline)],[{...operation,availableActions:['control.read']},'reviewer',now],[{...operation,status:'reconciliation_required'},'reviewer',now]])assert.equal(canApproveRelease(value,actor,time),false);
 for(const patch of [{projectId:'other'},{rowVersion:9007199254740993},{reviewVersion:'0'},{approvedBy:'requester'},{status:'success'},{observedState:'x'.repeat(129)},{deadline:'2026-10-23T18:02:00+08:00'},{internalGrant:true}])assert.equal(validateReleaseOperation({...operation,...patch},'project','release'),false);
});
test('investigation and operation lookup are read-only, scoped to exact original references',async()=>{
 const calls=[],investigation={schemaVersion:1,commandId:'command',matched:true,releaseEligible:true,reasonCode:'MATCHED',evidence:{journalId:'journal',journalVersion:'2',state:'result_unknown',held:true},availableActions:['control.read','control.release']};
 const client=createControlClient(context,async(url,options)=>{calls.push({url,options});return response(url.includes('investigation')?investigation:{schemaVersion:1,operation});});
 assert.deepEqual(await client.investigation('command'),investigation);assert.deepEqual(await client.releaseOperation('release'),operation);
 assert.equal(calls.every(call=>call.options.method!=='POST'),true);assert.equal(new URL(calls[0].url,'http://local').searchParams.get('commandId'),'command');
 await assert.rejects(createControlClient(context,async()=>response({...investigation,commandId:'other'})).investigation('command'),error=>error.status===502);
 await assert.rejects(createControlClient(context,async()=>response({schemaVersion:1,operation:{...operation,projectId:'other'}})).releaseOperation('release'),error=>error.status===502);
});
test('release requests bind evidence and original command CAS; approval binds both review versions',async()=>{
 const calls=[],client=createControlClient(context,async(url,options)=>{calls.push({url,options});return response({schemaVersion:1,operation});});
 await client.releaseRequest(request);assert.deepEqual(JSON.parse(calls[0].options.body),request);assert.equal(calls[0].options.headers['X-CSRF-Token'],'csrf');
 const approve={schemaVersion:1,projectId:'project',operationId:'release',expectedRowVersion:operation.rowVersion,reviewVersion:operation.reviewVersion};await client.releaseApprove(approve);assert.deepEqual(JSON.parse(calls[1].options.body),approve);
 for(const patch of [{approved:true},{observedState:''},{reason:'x'.repeat(513)},{expectedCommandRowVersion:1},{verificationMethod:'client_approved'}])await assert.rejects(client.releaseRequest({...request,...patch}),error=>error.status===400);
 assert.equal(calls.length,2);
});
test('lost release acknowledgement produces one POST and is recovered only through GET operation',async()=>{
 const calls=[],client=createControlClient(context,async(url,options)=>{calls.push({url,options});return options.method==='POST'?response({code:'UNKNOWN',message:'结果未知'},503):response({schemaVersion:1,operation});});
 await assert.rejects(client.releaseRequest(request),error=>error.status===503);await client.releaseOperation('release');assert.equal(calls.filter(call=>call.options.method==='POST').length,1);assert.equal(calls.length,2);
});
test('a fresh review preserves the original operation and binds its exact review version after read-only lookup',async()=>{
 const command={commandId:'command',rowVersion:'9007199254740993',status:'result_unknown',archived:false},evidence={releaseEligible:true,availableActions:['control.release']};
 const access={command,evidence,operation,operationId:operation.operationId,reviewLoaded:true,visible:true,pending:false,capabilities:{release:true},evidenceCommandVersion:command.rowVersion};
 assert.equal(canRequestReleaseReview(access),true);
 for(const patch of [{reviewLoaded:false},{evidence:null},{pending:true},{evidenceCommandVersion:'2'},{operationId:'replacement'},{operation:{...operation,status:'completed'}}])assert.equal(canRequestReleaseReview({...access,...patch}),false);
 const form={verificationMethod:'independent_readback',observedState:'重新独立回读为停止',evidenceReference:'inspection:24',reason:'原复核过期后重新核查'};
 const next=releaseReviewRequest({projectId:'project',command,form,operation,newOperationId:'must-not-replace-original'});
 assert.equal(next.operationId,'release');assert.equal(next.expectedReviewVersion,operation.reviewVersion);assert.equal(next.expectedCommandRowVersion,command.rowVersion);
 assert.equal(releaseReviewRequest({projectId:'project',command,form,operation:{...operation,status:'completed'},newOperationId:'new'}),null);
 const calls=[],client=createControlClient(context,async(url,options)=>{calls.push({url,options});return response({schemaVersion:1,operation:options.method==='POST'?{...operation,...form,rowVersion:'9007199254740994',reviewVersion:'9007199254740996'}:operation});});
 await client.releaseOperation('release');assert.equal(calls.filter(call=>call.options.method==='POST').length,0,'lookup never submits a new review');
 await client.releaseRequest(next);assert.deepEqual(JSON.parse(calls[1].options.body),next);assert.equal(calls.filter(call=>call.options.method==='POST').length,1);
 await assert.rejects(client.releaseRequest({...next,expectedReviewVersion:9007199254740995}),error=>error.status===400);
});
