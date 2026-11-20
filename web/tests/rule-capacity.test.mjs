import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {maximumAlarmRules} from '../features/alarms/capacity.mjs';
import {maximumCalculationDefinitions,validateConfiguration} from '../features/calculations/model.mjs';
import {createAlarmClient} from '../features/alarms/client.mjs';
import {createRule} from '../features/alarms/model.mjs';
import {listPage} from '../features/common/list-page.mjs';
test('10000 alarm rules load completely and 10001 fail closed',async()=>{
 const rule={...createRule('project','draft'),ruleId:'rule',nodeId:'node',pointId:'point',bindingId:'binding',channelId:'channel'};
 const rules=Array.from({length:maximumAlarmRules},(_,i)=>({rule:{...rule,ruleId:`rule-${i}`},enabled:true,rowVersion:'1'}));
 const client=createAlarmClient({projectId:'project',revisionId:'draft'},async()=>new Response(JSON.stringify({schemaVersion:1,projectId:'project',revisionId:'draft',revisionRowVersion:'1',rules}),{headers:{'Content-Type':'application/json'}}));
 assert.equal((await client.draft()).rules.length,10000);
 rules.push({rule:{...rule,ruleId:'overflow'},enabled:true,rowVersion:'1'});
 await assert.rejects(client.draft());
});
test('4096 calculation definitions validate; an additional definition is rejected',()=>{
 const definitions=Array.from({length:maximumCalculationDefinitions},(_,i)=>({pointId:`result-${i}`,valueType:'float64',unit:'V',maxSkewMillis:100,inputs:[{pointId:'input',nodeId:'node',valueType:'float64',unit:'V',maxAgeMillis:1000}],expression:{op:'ref',pointId:'input'}}));
 const config={schemaVersion:1,projectId:'project',revisionId:'draft',definitions};
 assert.deepEqual(validateConfiguration(config),[]);
 definitions.push({...definitions[0],pointId:'overflow'});assert.notDeepEqual(validateConfiguration(config),[]);
});
test('paging preserves every rule and clamps after deletion or filtering',()=>{
 const rules=Array.from({length:10000},(_,i)=>i);const pages=[];
 for(let page=1;page<=100;++page)pages.push(...listPage(rules,page).rows);
 assert.deepEqual(pages,rules);assert.equal(listPage(rules,101).page,100);
 assert.deepEqual(listPage([1],100).rows,[1]);assert.deepEqual(listPage([],100).rows,[]);
});
test('independent forwarding projection accepts the same calculation count',()=>{
 const source=readFileSync(new URL('../../server/integration/forward/src/ForwardingModelProjection_p.h',import.meta.url),'utf8');
 assert.match(source,new RegExp(`\\.toArray\\(\\)\\.size\\(\\)>${maximumCalculationDefinitions}`));
});
