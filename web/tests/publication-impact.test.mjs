import test from 'node:test';
import assert from 'node:assert/strict';
import {needsPublicationImpactReview,readPublicationImpact,samePublicationImpact} from '../features/project/publication-impact.mjs';

const group=(section,label,extra={})=>({section,label,added:0,changed:1,removed:0,sensitive:0,examples:[],...extra});
const report=(...groups)=>({schemaVersion:1,projectId:'p',revisionId:'draft-1',revisionRowVersion:'3',activeRevisionId:'rev-1',projectRowVersion:'5',groups});
test('ordinary edits on the current page keep one-click publish',()=>{
  assert.equal(needsPublicationImpactReview(report(group('acquisition','采集点位')),'acquisition'),false);
  assert.equal(needsPublicationImpactReview(report(group('forwarding','转发逐点映射')),'forwarding'),false);
});
test('cross-page, first activation and sensitive changes require review',()=>{
  for(const changes of [
    report(group('forwarding','转发逐点映射')),
    report(group('acquisition','采集通道',{sensitive:1})),
    report(group('acquisition','采集点位',{sensitive:1})),
    report(group('acquisition','采集点位',{removed:1})),
    {...report(),activeRevisionId:''},
  ])assert.equal(needsPublicationImpactReview(changes,'acquisition'),true);
  assert.equal(needsPublicationImpactReview(report(group('acquisition','采集点位')),'forwarding'),true);
});
test('confirmation cannot be reused after a draft, active revision or project version changes',()=>{
  const reviewed=report(group('acquisition','采集点位',{sensitive:1}));
  assert.equal(samePublicationImpact(reviewed,{...reviewed}),true);
  for(const key of ['revisionId','activeRevisionId','revisionRowVersion','projectRowVersion'])
    assert.equal(samePublicationImpact(reviewed,{...reviewed,[key]:'9'}),false);
});
test('reject mismatched read-only report',async()=>{
  const send=payload=>async()=>new Response(JSON.stringify(payload),{status:200});
  const good=report(group('acquisition','采集点位'));
  assert.deepEqual(await readPublicationImpact('p','draft-1',send(good)),good);
  await assert.rejects(readPublicationImpact('p','draft-1',send({...good,revisionId:'draft-2'})),/未发布/);
  await assert.rejects(readPublicationImpact('p','draft-1',send(report(group('other','其他',{sensitive:2})))),/未发布/);
});
