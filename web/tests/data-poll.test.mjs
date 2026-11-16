import test from 'node:test';
import assert from 'node:assert/strict';
import {pollDirectory} from '../features/data/poll.mjs';
const flush = () => new Promise(resolve => setImmediate(resolve));
test('directory polling allows one in-flight read and ignores late canceled responses', async () => {
  const requests = [], displayed = [];let tick, cleared = false;
  const stop = pollDirectory(async (isActive, initial) => {
    const result = await new Promise(resolve => requests.push({resolve, initial}));
    if (isActive()) displayed.push(result);
  }, {setInterval(callback) {tick = callback;return 1;}, clearInterval() {cleared = true;}});
  tick();tick();tick();assert.equal(requests.length, 1);assert.equal(requests[0].initial, true);
  requests[0].resolve('current page');await flush();assert.deepEqual(displayed, ['current page']);
  tick();assert.equal(requests.length, 2);assert.equal(requests[1].initial, false);
  stop();requests[1].resolve('old page');await flush();assert.deepEqual(displayed, ['current page']);assert.equal(cleared, true);
  tick();assert.equal(requests.length, 2);
});
test('hidden ticks skip catalog reads and returning waits for the next scheduled tick', async () => {
  let tick, foreground = true, calls = 0;
  const stop = pollDirectory(async () => {calls++;}, {
    setInterval(callback, interval) {assert.equal(interval, 30000);tick = callback;return 1;},
    clearInterval() {}
  }, 30000, () => foreground);
  await flush();assert.equal(calls, 1);
  foreground = false;tick();tick();await flush();assert.equal(calls, 1);
  foreground = true;await flush();assert.equal(calls, 1);
  tick();await flush();assert.equal(calls, 2);
  stop();tick();await flush();assert.equal(calls, 2);
});
test('manual directories read once without scheduling and cancel late responses', async () => {
  let finish, calls = 0;
  const displayed = [];
  const timers = {setInterval() {assert.fail('Manual refresh must not schedule polling');}, clearInterval() {assert.fail('No polling timer exists');}};
  const stop = pollDirectory(async (isActive, initial) => {
    calls++;assert.equal(initial, true);
    const result = await new Promise(resolve => {finish = resolve;});
    if (isActive()) displayed.push(result);
  }, timers, 0);
  assert.equal(calls, 1);stop();finish('old view');await flush();
  assert.deepEqual(displayed, []);
  pollDirectory(async () => {calls++;}, timers, 0)();await flush();
  assert.equal(calls, 2);
});
