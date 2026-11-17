import test from 'node:test';
import assert from 'node:assert/strict';
import {previewIec104Numbering} from '../features/forwarding/renumber.mjs';

const mapping = (mappingId, destinationId, ioa) => ({mappingId,destinationId,iec104Address:{ioa,typeId:1}});
test('each destination can use the same start and selection order is preserved', () => {
  const rows=[mapping('a','one',100),mapping('b','one',101),mapping('c','two',1)];
  const before=structuredClone(rows);
  assert.deepEqual(previewIec104Numbering(rows,'one',['b','a'],1),[
    {mappingId:'b',oldIoa:101,ioa:1},{mappingId:'a',oldIoa:100,ioa:2}]);
  assert.deepEqual(rows,before);
});
test('rejects invalid, stale, colliding and out-of-range selections', () => {
  const rows=[mapping('a','one',10),mapping('b','one',2),mapping('c','two',1)];
  assert.throws(()=>previewIec104Numbering(rows,'one',['a'],2),/冲突/);
  assert.throws(()=>previewIec104Numbering(rows,'one',['a'],4,[{destinationId:'one',firstInputIoa:1,lastInputIoa:2,firstOutputIoa:3}]),/冲突/);
  assert.throws(()=>previewIec104Numbering(rows,'one',['a','b'],0xffffff),/上限/);
  assert.throws(()=>previewIec104Numbering(rows,'one',['c'],1),/已变化/);
  assert.throws(()=>previewIec104Numbering(rows,'one',[],1),/勾选/);
  assert.throws(()=>previewIec104Numbering(rows,'one',['a'],0),/整数/);
});
