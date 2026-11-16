import test from 'node:test';
import assert from 'node:assert/strict';
import {createPublishedPageClient,validatePublishedPage} from '../features/project/published-client.mjs';
import {publishedFixture} from './fixtures/published-configuration.mjs';
const fixture=()=>({...publishedFixture(),pointCount:1,nextAfterPointId:null,filter:{channelId:'',equipmentId:'',text:''}});
test('200k directory sends only the requested page and pins next page to its revision',async()=>{
  const calls=[];const body=fixture();body.pointCount=200000;body.nextAfterPointId='point-1';
  const client=createPublishedPageClient({projectId:body.projectId,revisionId:body.revisionId},async(url,options)=>{calls.push({url,options});return new Response(JSON.stringify(body));});
  const page=await client.read({limit:1});assert.equal(page.pointCount,200000);assert.equal(page.points.length,1);
  assert.match(calls[0].url,/published\/page/);assert.equal(calls[0].options.method||'GET','GET');
  body.points[0].pointId='point-2';body.nextAfterPointId='point-2';
  await client.read({limit:1,afterPointId:'point-1',expectedRevisionRowVersion:page.revisionRowVersion});
  const url=new URL(calls[1].url,'https://example.test');assert.equal(url.searchParams.get('expectedRevisionRowVersion'),'9007199254740993');
  assert.equal(calls.length,2);
});
test('partial page does not mistake other-page directory bindings for missing points',()=>{
  const body=fixture();body.points[0].pointId='point-2';
  assert.equal(validatePublishedPage(body,body.projectId,body.revisionId).directory.equipment.length,1);
});
test('invalid page boundaries, counts, filter scopes and revisions are rejected',()=>{
  const mutations=[b=>{b.pointCount=200001;},b=>{b.pointCount=0;},b=>{b.points.push(b.points[0]);},b=>{b.nextAfterPointId='point-0';},
    b=>{b.filter.channelId='other';},b=>{b.filter.extra=true;},b=>{b.revisionRowVersion='2';},b=>{b.approved=true;},b=>{b.directory.projectId='other';}];
  for(const mutate of mutations){const b=fixture();mutate(b);assert.throws(()=>validatePublishedPage(b,b.projectId,b.revisionId,{expectedRevisionRowVersion:'9007199254740993'}));}
  const b=fixture();assert.throws(()=>validatePublishedPage(b,b.projectId,b.revisionId,{afterPointId:'point-1'}));
  b.filter.channelId='missing';assert.throws(()=>validatePublishedPage(b,b.projectId,b.revisionId,{channelId:'missing'}));
  b.filter.channelId='';b.filter.equipmentId='missing';assert.throws(()=>validatePublishedPage(b,b.projectId,b.revisionId,{equipmentId:'missing'}));
});
test('invalid cursors cannot fetch and server errors do not trigger a full snapshot fallback',async()=>{
  let calls=0;const client=createPublishedPageClient({projectId:'p',revisionId:'r'},async()=>{calls++;return new Response('{}',{status:403});});
  for(const options of [{afterPointId:'p-1'},{limit:101},{text:'\0'},{limit:0},{expectedRevisionRowVersion:'0'}])await assert.rejects(client.read(options));
  assert.equal(calls,0);await assert.rejects(client.read(),e=>e.status===403);assert.equal(calls,1);
});
