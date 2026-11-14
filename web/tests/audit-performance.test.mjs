import test from 'node:test';
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {auditCategoryNames,auditLevelNames,performanceWindows,performanceSegments} from '../features/identity/audit-categories.mjs';
import {validatePage,auditQuery,auditCsv} from '../features/identity/model.mjs';
const window=(id,start,sourceId='generation')=>({auditId:String(id),projectId:'',actorId:'scada-runtime',subjectId:'http',subjectType:'system',action:'performance.http.window',outcome:'success',occurredAt:'2026-11-14T01:00:00.000Z',moduleId:'performance',categories:['performance'],level:'info',context:{sourceId},details:{windowStartedAt:new Date(start).toISOString(),windowEndedAt:new Date(start+60000).toISOString(),windowDurationMs:60000,requestCount:'100',errorCount:'0',deniedCount:'0',slowCount:'1',suppressedCount:'0',durationCappedCount:'0',excludedCount:'0',meanDurationMs:100,maxDurationMs:1200,p50UpperMs:100,p95UpperMs:1000,p99UpperMs:2500}});
test('category/level vocabulary agrees with the single server catalog',async()=>{
 const catalog=JSON.parse(await readFile(new URL('../../contracts/audit/v1/classification.json',import.meta.url)));
 assert.deepEqual(Object.keys(auditCategoryNames),catalog.categories.map(r=>r.id));assert.deepEqual(Object.values(auditCategoryNames),catalog.categories.map(r=>r.label));
 assert.deepEqual(Object.keys(auditLevelNames),catalog.levels);
});
test('category and level filters validate responses before display and are included in export',()=>{
 const row=window(10,Date.parse('2026-11-14T01:00:00Z')),body={schemaVersion:1,projectId:'project-1',availableActions:['listInstanceAudit'],audit:[row],throughAuditId:'10',nextAfter:''};
 assert.equal(validatePage(body,'audit','project-1','',50,{auditScope:'instance',category:'performance',level:'info'}),true);
 assert.equal(validatePage(body,'audit','project-1','',50,{category:'network'}),false);
 assert.equal(validatePage({...body,audit:[{...row,level:'debug'}]},'audit','project-1'),false);
 assert.equal(validatePage({...body,audit:[{...row,categories:['performance','performance']}]},'audit','project-1'),false);
 assert.deepEqual(auditQuery({offset:'Z',from:'',until:'',category:'performance',level:'warning'}),{category:'performance',level:'warning'});
 assert.throws(()=>auditQuery({category:'invented'}),/分类/);assert.match(auditCsv([row]),/性能/);assert.match(auditCsv([row]),/信息/);
});
test('performance trend separates missing windows and process generations',()=>{
 const start=Date.parse('2026-11-14T01:00:00Z');
 const windows=performanceWindows([window(4,start+240000,'new'),window(3,start+180000),window(2,start+60000),window(1,start)]);
 assert.equal(windows.length,4);assert.deepEqual(performanceSegments(windows).map(s=>s.length),[2,1,1]);
 const invalid=window(5,start);invalid.details.requestCount='0';assert.equal(performanceWindows([invalid]).length,0);
 const invalidMean=window(6,start);invalidMean.details.meanDurationMs=9999;assert.equal(performanceWindows([invalidMean]).length,0);
 const invalidCounter=window(7,start);invalidCounter.details.errorCount='18446744073709551616';assert.equal(performanceWindows([invalidCounter]).length,0);
});
test('retention order survives UTC rollback and invalid windows cannot bridge a gap',()=>{
 const start=Date.parse('2026-11-14T01:00:00Z');
 const first=window(1,start),rollback=window(2,start+60000),third=window(3,start-60000);
 rollback.details.windowEndedAt=new Date(start+30000).toISOString();
 const windows=performanceWindows([third,rollback,first]);
 assert.deepEqual(windows.map(w=>w.sequence),['1','2','3']);assert.equal(windows.at(-1).end,start);
 assert.deepEqual(performanceSegments(windows).map(s=>s.length),[1,1]);
});
