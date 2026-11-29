import test from 'node:test';
import assert from 'node:assert/strict';
import {publicationPresentation,publicationVersions,canReviewSavedForwardSetup,singlePageView} from '../features/project/publication-presentation.mjs';

test('a node receipt does not update the displayed draft or central revision', () => {
  const task = {nodeId:'node',revisionId:'candidate',status:'node_applied_pending_commit'};
  const versions = {draftRevisionId:'candidate',activeRevisionId:'previous',task};
  assert.deepEqual(publicationVersions(versions), {draft:'candidate',published:'previous',applied:'node · candidate（待中心确认）'});
  assert.equal(publicationVersions({...versions, task:{...task,status:'actual_unknown'}}).applied, '未核验');
  const batch = {nodes:[{nodeId:'a',appliedProof:{configRevision:'candidate'}},{nodeId:'b'}]};
  assert.deepEqual(publicationVersions({...versions,batch}), {draft:'candidate',published:'previous',applied:'1 / 2 个节点已有应用回执'});
});

test('review and a rejected pending task stay in the publication step until explicitly returning',()=>{
  const review=publicationPresentation({phase:'review'},{view:'publication',showOriginal:true});
  assert.equal(review.focused,true);assert.match(review.description,/正在发布/);assert.match(review.title,/检查通过/);
  const rejected=publicationPresentation({phase:'pending'},{view:singlePageView('publication','forward'),showOriginal:true});
  assert.equal(rejected.visible,true);assert.equal(rejected.focused,true);assert.match(rejected.title,/结果/);
  assert.equal(publicationPresentation({phase:'pending'},{view:'acquisition',showOriginal:false}).visible,false);
  assert.equal(singlePageView('acquisition','forward'),'setup');
  for (const business of ['forward','auxiliary','central']) {
    assert.equal(singlePageView('publication',business),'publication');
    assert.equal(singlePageView('forwarding',business),'forwarding');
  }
  for(const phase of ['submitting','publishing','waiting','unknown'])assert.equal(publicationPresentation({phase},{view:'setup'}).focused,true);
});
test('only unchanged generated setup with saved forwarding skips regeneration',()=>{
  const input={loaded:{revisionId:'draft',generationInputCurrent:true,forwardingSaved:true},revisionId:'draft'};
  assert.equal(canReviewSavedForwardSetup(input),true);
  for(const field of ['dirty','receiverPending','planFields','uncertain','pending'])assert.equal(canReviewSavedForwardSetup({...input,[field]:true}),false);
  assert.equal(canReviewSavedForwardSetup({...input,revisionId:'other'}),false);
  for(const loaded of [null,{...input.loaded,generationInputCurrent:false},{...input.loaded,forwardingSaved:false}])assert.equal(canReviewSavedForwardSetup({...input,loaded}),false);
});
