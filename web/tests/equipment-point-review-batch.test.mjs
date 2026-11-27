import assert from 'node:assert/strict';
import test from 'node:test';
import {equipmentReviewPointIds,readEquipmentPointReviewBatch} from '../features/equipment/point-review-batch.mjs';

const revisionRowVersion = '26';
const signal = new AbortController().signal;
const rows = Array.from({length:2001}, (_,i) => ({id:`point-${String(i+1).padStart(4,'0')}`}));
const pointIds = equipmentReviewPointIds({equipment:[
  {pointBindings:[{pointId:rows[3].id},{pointId:rows[2000].id}]},
  {pointBindings:[{pointId:rows[3].id}]},
]});

function listPoints(points, calls = []) {
  return async cursor => {
    calls.push(cursor);
    const offset = cursor ? points.findIndex(point => point.id === cursor)+1 : 0;
    const page = points.slice(offset,offset+50);
    return {
      revisionRowVersion, points:page,
      nextAfterPointId:offset+page.length < points.length ? page.at(-1).id : null,
    };
  };
}

test('exactly 2,000 points still populate the normal binding list in one batch', async() => {
  const points = rows.slice(0,2000);
  const batch = await readEquipmentPointReviewBatch({list:listPoints(points),revisionRowVersion,pointIds,signal});
  assert.equal(batch.readCount,2000);
  assert.equal(batch.cursor,'');
  assert.deepEqual(batch.boundPoints,[rows[3]]);
  assert.deepEqual(batch.bindingPage,{points,cursor:''});
});

test('2,001 points resume from the saved cursor and include bound points beyond the first batch', async() => {
  const calls = [];
  const list = listPoints(rows,calls);
  const first = await readEquipmentPointReviewBatch({list,revisionRowVersion,pointIds,signal});
  assert.equal(first.readCount,2000);
  assert.equal(calls.length,40);
  assert.deepEqual(first.boundPoints,[rows[3]]);
  assert.deepEqual(first.bindingPage,{points:rows.slice(0,50),cursor:rows[49].id});

  const second = await readEquipmentPointReviewBatch({list,revisionRowVersion,pointIds,previous:first,signal});
  assert.equal(calls.length,41);
  assert.equal(calls.at(-1),rows[1999].id);
  assert.deepEqual(second,{boundPoints:[rows[3],rows[2000]],readCount:2001,cursor:'',bindingPage:null});
  assert.deepEqual(first.boundPoints,[rows[3]]);
});

test('a changed revision invalidates the continuation without mutating the prior batch', async() => {
  const list = listPoints(rows);
  const first = await readEquipmentPointReviewBatch({list,revisionRowVersion,pointIds,signal});
  await assert.rejects(readEquipmentPointReviewBatch({
    list:async cursor => ({...await list(cursor),revisionRowVersion:'27'}),
    revisionRowVersion,pointIds,previous:first,signal,
  }),{status:409});
  assert.equal(first.readCount,2000);
  assert.deepEqual(first.boundPoints,[rows[3]]);
});

test('an aborted continuation discards the page and a retry starts at the same cursor', async() => {
  const calls = [];
  const list = listPoints(rows,calls);
  const first = await readEquipmentPointReviewBatch({list,revisionRowVersion,pointIds,signal});
  const controller = new AbortController();
  await assert.rejects(readEquipmentPointReviewBatch({
    list:async cursor => {
      const body = await list(cursor);
      controller.abort();
      return body;
    },
    revisionRowVersion,pointIds,previous:first,signal:controller.signal,
  }),{name:'AbortError'});
  const retry = await readEquipmentPointReviewBatch({list,revisionRowVersion,pointIds,previous:first,signal});
  assert.deepEqual(calls.slice(-2),[first.cursor,first.cursor]);
  assert.equal(retry.readCount,2001);
});
