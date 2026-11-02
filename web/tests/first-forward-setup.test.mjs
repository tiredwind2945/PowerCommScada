import test from 'node:test';
import assert from 'node:assert/strict';
import {firstForwardSetupIncomplete} from '../workspaces/engineering/first-forward-setup.mjs';

test('first forward project remains gated until generation succeeds', () => {
  const project={status:'pending_activation',activeRevisionId:null};
  assert.equal(firstForwardSetupIncomplete({business:'forward',project}),true);
  assert.equal(firstForwardSetupIncomplete({business:'forward',project,generated:false}),true);
  assert.equal(firstForwardSetupIncomplete({business:'forward',project,generated:true}),false);
  assert.equal(firstForwardSetupIncomplete({business:'forward',project:{...project,activeRevisionId:'active'}}),false);
  assert.equal(firstForwardSetupIncomplete({business:'auxiliary',project}),false);
  assert.equal(firstForwardSetupIncomplete({business:'forward',project:null}),false);
});
