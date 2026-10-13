import test from 'node:test';
import assert from 'node:assert/strict';
import {createDeferredDialogSubmit} from '../features/screens/dialog-submit.mjs';

const setup = () => {
  const calls = [], frames = new Map();
  let id = 0;
  const state = {latest: {disabled: false, onSubmit: () => calls.push('old submit')}, invalid: null, valid: true};
  const active = {blur: () => {calls.push('blur');form.ownerDocument.activeElement = null;}};
  const form = {ownerDocument: {activeElement: active}, contains: element => element === active,
    querySelector: () => state.invalid, reportValidity: () => {calls.push('validate');return state.valid;}};
  state.form = form;
  const controller = createDeferredDialogSubmit({getForm: () => state.form, getLatest: () => state.latest,
    schedule: callback => {frames.set(++id, callback);return id;}, cancel: frame => frames.delete(frame)});
  return {controller, state, active, calls, flush: () => {const ready = [...frames.values()];frames.clear();ready.forEach(callback => callback());}};
};

test('dialog submissions blur numeric drafts before using the next render callback', () => {
  const {controller, state, active, calls, flush} = setup();
  active.blur = () => {calls.push('blur');state.form.ownerDocument.activeElement = null;state.latest = {disabled: false, onSubmit: () => calls.push('committed submit')};};
  assert.equal(controller.request(), true);
  assert.deepEqual(calls, ['blur']);
  flush();
  assert.deepEqual(calls, ['blur', 'validate', 'committed submit']);
});

test('invalid drafts focus their field and block saving the previous valid value', () => {
  const {controller, state, active, calls, flush} = setup();
  active.blur = () => {calls.push('blur');state.invalid = {focus: () => calls.push('invalid focus')};};
  assert.equal(controller.request(), false);flush();
  assert.deepEqual(calls, ['blur', 'invalid focus']);
});

test('repeated keyboard or form submits in one frame invoke the action once', () => {
  const {controller, calls, flush} = setup();
  assert.equal(controller.request(), true);
  assert.equal(controller.request(), false);
  assert.equal(controller.request(), false);
  flush();
  assert.deepEqual(calls, ['blur', 'validate', 'old submit']);
});

test('latest disabled state and native required-field validation block submission', () => {
  const {controller, state, active, calls, flush} = setup();
  state.latest.disabled = true;
  assert.equal(controller.request(), false);
  state.latest.disabled = false;controller.request();state.latest.disabled = true;flush();
  assert.deepEqual(calls, ['blur']);
  state.latest.disabled = false;state.valid = false;state.form.ownerDocument.activeElement = active;controller.request();flush();
  assert.deepEqual(calls, ['blur', 'blur', 'validate']);
});

test('an initially invalid draft queues no old-value save after the user immediately corrects it', () => {
  const {controller, state, active, calls, flush} = setup();
  active.blur = () => {calls.push('blur invalid');state.invalid = {focus: () => calls.push('invalid focus')};};
  assert.equal(controller.request(), false);
  state.invalid = null;
  flush();
  assert.deepEqual(calls, ['blur invalid', 'invalid focus']);
  active.blur = () => {
    calls.push('blur corrected');state.form.ownerDocument.activeElement = null;
    state.latest = {disabled: false, onSubmit: () => calls.push('save precision 4')};
  };
  assert.equal(controller.request(), true);flush();
  assert.deepEqual(calls, ['blur invalid', 'invalid focus', 'blur corrected', 'validate', 'save precision 4']);
});

test('edits arriving before the scheduled frame are committed before reading the save callback', () => {
  const {controller, state, active, calls, flush} = setup();
  controller.request();
  state.form.ownerDocument.activeElement = active;
  active.blur = () => {
    calls.push('blur newer draft');state.form.ownerDocument.activeElement = null;
    state.latest = {disabled: false, onSubmit: () => calls.push('save newer draft')};
  };
  flush();
  assert.deepEqual(calls, ['blur', 'blur newer draft', 'validate', 'save newer draft']);
});

test('invalid edits arriving during the queued frame block the action and focus the error', () => {
  const {controller, state, active, calls, flush} = setup();
  controller.request();
  state.form.ownerDocument.activeElement = active;
  active.blur = () => {calls.push('blur newer invalid');state.invalid = {focus: () => calls.push('invalid focus')};};
  flush();
  assert.deepEqual(calls, ['blur', 'blur newer invalid', 'invalid focus']);
});

test('closing or replacing a dialog cancels its pending action', () => {
  const closed = setup();
  closed.controller.request();closed.controller.dispose();closed.flush();
  assert.deepEqual(closed.calls, ['blur']);
  assert.equal(closed.controller.request(), false);
  const replaced = setup();
  replaced.controller.request();replaced.state.form = null;replaced.flush();
  assert.deepEqual(replaced.calls, ['blur']);
});
