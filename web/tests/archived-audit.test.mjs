import test from 'node:test';
import assert from 'node:assert/strict';
import {createIdentityClient} from '../features/identity/client.mjs';
import {validateArchivedAudit} from '../features/identity/archived-audit.mjs';
const receipt={auditId:'9007199254741999',projectId:'p',action:'audit.retention.record',moduleId:'audit.retention',subjectId:'original-id',details:{retiredSequence:'9007199254740993',retiredPayloadSha256:'a'.repeat(64),archiveSha256:'b'.repeat(64)}};
const body=()=>({schemaVersion:1,projectId:'p',auditScope:'project',receiptAuditId:receipt.auditId,archiveSetSha256:'c'.repeat(64),archiveSha256s:['b'.repeat(64)],original:{sequence:receipt.details.retiredSequence,payloadSha256:receipt.details.retiredPayloadSha256,event:{recordType:'auditEvent',schemaVersion:1,projectId:'p',stableId:'original-id',actorId:'actor',action:'network.channel.window',moduleId:'integration.forward',subjectType:'channel',subjectId:'channel',outcome:'success',occurredAt:'2025-01-01T00:00:00.000Z',context:{requestId:'request',sessionId:'',sourceId:'source',reasonCode:'',taskId:'',commandId:'',configRevision:'',authzVersion:'0'},details:{sampledNanos:999999999,receivedBytes:'18446744073709551615',currentDisplayName:'中文原文'}}}});
const response=(value,status=200)=>({ok:status===200,status,json:async()=>value});
test('archive read uses selected receipt and only typed query keys',async()=>{
 let seen;const signal=new AbortController().signal;const client=createIdentityClient({projectId:'p'},async(url,options)=>{seen={url,options};return response(body());});
 const result=await client.archivedAudit(receipt,'project',signal);assert.equal(result.original.sequence,'9007199254740993');
 const query=new URL(seen.url,'https://scada.test').searchParams;assert.deepEqual([...query.keys()],['schemaVersion','projectId','auditScope','receiptAuditId']);assert.equal(query.get('receiptAuditId'),receipt.auditId);assert.equal(seen.options.cache,'no-store');assert.equal(seen.options.credentials,'same-origin');
});
test('archive response binds scope, original identity, sequence, digest and provenance',()=>{
 assert.equal(validateArchivedAudit(body(),receipt,'p','project'),true);
 for(const corrupt of [b=>b.original.event.projectId='other',b=>b.original.event.stableId='other',b=>b.original.sequence='9007199254740994',b=>b.original.payloadSha256='f'.repeat(64),b=>b.archiveSha256s=['a'.repeat(64)],b=>b.archiveSha256s.push('b'.repeat(64)),b=>b.receiptAuditId='1',b=>b.auditScope='instance',b=>b.manifestFile='/private/file',b=>b.original.event.context.authzVersion=1]){const value=body();corrupt(value);assert.equal(validateArchivedAudit(value,receipt,'p','project'),false);}
 const instanceReceipt={...receipt,projectId:''};const instance=body();instance.auditScope='instance';instance.original.event.projectId='';assert.equal(validateArchivedAudit(instance,instanceReceipt,'p','instance'),true);assert.equal(validateArchivedAudit(instance,instanceReceipt,'p','project'),false);
});
test('invalid receipts fail before network and malformed response fails closed',async()=>{
 let calls=0;const client=createIdentityClient({projectId:'p'},async()=>{calls++;return response(body());});
 for(const [r,scope] of [[{...receipt,projectId:'other'},'project'],[receipt,'all'],[{...receipt,action:'audit.query'},'project']])await assert.rejects(client.archivedAudit(r,scope),/回执|范围/);
 assert.equal(calls,0);await assert.rejects(createIdentityClient({projectId:'p'},async()=>response({...body(),receiptAuditId:'2'})).archivedAudit(receipt,'project'),/不一致/);
});
test('revoked or unavailable archive never yields an original',async()=>{
 await assert.rejects(createIdentityClient({projectId:'p'},async()=>{throw new Error('offline');}).archivedAudit(receipt,'project'),/读取未完成/);
 for(const status of [401,403,404,503])await assert.rejects(createIdentityClient({projectId:'p'},async()=>response({message:'无法回查'},status)).archivedAudit(receipt,'project'),error=>error.status===status);
});
