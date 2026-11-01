import test from 'node:test';
import assert from 'node:assert/strict';
import {draftPointAddress, sortDraftPointRows} from '../src/engineering/quick-forward-browse-model.mjs';

const binding = (ioa, channelId='channel-1', enabled=true) => ({ioa, channelId, enabled});
const point = (id, inputs, extra={}) => ({id, inputs, ...extra});

test('按数值地址升序，保留每个点的来源与接收端索引，地址相同时稳定区分通道', () => {
  const rows = [
    {point:point('p-10', [binding(10)]), index:21, candidate:{row:3}},
    {point:point('p-2b', [binding(2,'channel-b')]), index:7, candidate:{row:5}},
    {point:point('p-100', [binding(100)]), index:1, candidate:{row:2}},
    {point:point('p-0', [binding(0)]), index:3, candidate:{row:1}},
    {point:point('p-2a', [binding(2,'channel-a')]), index:8, candidate:{row:4}},
  ];
  const sorted = sortDraftPointRows(rows);
  assert.deepEqual(sorted.map(row=>row.point.id), ['p-0','p-2a','p-2b','p-10','p-100']);
  assert.deepEqual(sorted.map(row=>row.index), [3,8,7,21,1]);
  assert.deepEqual(sorted.map(row=>row.candidate.row), [1,4,5,3,2]);
  assert.equal(rows[0].point.id, 'p-10');
});

test('只把唯一启用的输入当作采集地址，其他点排在已绑定地址之后', () => {
  const unbound=point('unbound', [binding(1,'channel-1',false)]);
  const conflict=point('conflict', [binding(2),binding(3,'channel-2')]);
  const calculated=point('calculated', [], {sourceKind:'calculated'});
  const active=point('active', [binding(88),binding(2,'channel-2',false)]);
  assert.equal(draftPointAddress(unbound).label,'未绑定');
  assert.equal(draftPointAddress(conflict).label,'多重绑定');
  assert.equal(draftPointAddress(calculated).label,'计算点');
  assert.deepEqual(draftPointAddress(active),{address:88,channelId:'channel-1',label:'88'});
  const rows=sortDraftPointRows([unbound,conflict,calculated,active].map(point=>({point})));
  assert.equal(rows[0].point.id,'active');
  assert.ok(rows.slice(1).every(row=>row.binding.address===null));
});
