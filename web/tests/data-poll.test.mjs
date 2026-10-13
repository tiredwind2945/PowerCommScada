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
