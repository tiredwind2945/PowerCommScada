import test from 'node:test';
import assert from 'node:assert/strict';
import {canSwitchConfigurationSection as canSwitch} from '../features/common/configuration-navigation.mjs';

test('pending forms never leave their section, including through recovery navigation', () => {
  assert.equal(canSwitch({current:'forwarding', next:'publication', pending:true, busy:true, recoverySection:'publication'}), false);
  assert.equal(canSwitch({current:'forwarding', next:'acquisition', pending:true}), false);
  assert.equal(canSwitch({current:'forwarding', next:'forwarding', pending:true, busy:true}), true);
});
test('busy operation permits only the explicitly designated recovery section', () => {
  assert.equal(canSwitch({current:'acquisition', next:'publication', busy:true}), false);
  assert.equal(canSwitch({current:'acquisition', next:'publication', busy:true, recoverySection:'publication'}), true);
  assert.equal(canSwitch({current:'publication', next:'forwarding', busy:true, recoverySection:'publication'}), false);
  assert.equal(canSwitch({current:'forwarding', next:'publication'}), true);
});


test('returning to a restored operation requires a single known pending owner', () => {
  assert.equal(canSwitch({current:'acquisition', next:'forwarding', pending:true, pendingOwner:'forwarding', busy:true}), true);
  assert.equal(canSwitch({current:'forwarding', next:'publication', pending:true, pendingOwner:'forwarding', recoverySection:'publication'}), false);
  assert.equal(canSwitch({current:'acquisition', next:'forwarding', pending:true}), false);
});
