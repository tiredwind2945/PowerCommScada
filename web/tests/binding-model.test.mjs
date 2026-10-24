import test from 'node:test';
import assert from 'node:assert/strict';
import {IEC104_INPUT_TYPES, IEC104_OUTPUT_TYPES, inputTypeIds, outputTypeIds, iec104TypeLabel, iec104TypeOptions, validateAddress} from '../shared/binding-ui/model.mjs';

test('input and output TypeIds match existing versioned binding capability', () => {
  assert.deepEqual(IEC104_INPUT_TYPES, [1, 2, 3, 4, 9, 10, 11, 12, 13, 14, 15, 21, 30, 31, 34, 35, 36, 37]);
  assert.deepEqual(IEC104_OUTPUT_TYPES, [1, 13]);
  assert.equal(inputTypeIds, IEC104_INPUT_TYPES);
  assert.equal(outputTypeIds, IEC104_OUTPUT_TYPES);
  assert.equal(Object.isFrozen(IEC104_INPUT_TYPES), true);
  assert.equal(Object.isFrozen(IEC104_OUTPUT_TYPES), true);
});

test('every permitted TypeId validates and retains integer numeric identity', () => {
  for (const typeId of IEC104_INPUT_TYPES) assert.equal(validateAddress({ioa: 0, typeId}), '');
  for (const typeId of IEC104_OUTPUT_TYPES) assert.equal(validateAddress({ioa: 16777215, typeId}, IEC104_OUTPUT_TYPES), '');
  assert.match(validateAddress({ioa: 0, typeId: 30}, IEC104_OUTPUT_TYPES), /TypeId/);
  assert.match(validateAddress({ioa: 0, typeId: 13}, [1]), /TypeId/);
});

test('IOA accepts only numeric integers in the complete protocol address range', () => {
  for (const ioa of [-1, 16777216, 0.5, '0', '1', true, null, undefined, NaN, Infinity]) assert.match(validateAddress({ioa, typeId: 1}), /IOA/);
  for (const ioa of [0, 1, 16777215]) assert.equal(validateAddress({ioa, typeId: 1}), '');
  assert.match(validateAddress(null), /IOA/);
});

test('TypeId rejects coercion and host-invalid selections without mutating input', () => {
  for (const typeId of [0, 255, 1.5, '1', true, null, undefined, NaN, Infinity]) assert.match(validateAddress({ioa: 1, typeId}), /TypeId/);
  const address = {ioa: 2, typeId: 13, extra: 'preserve'};
  const snapshot = structuredClone(address);
  assert.equal(validateAddress(address), '');
  assert.deepEqual(address, snapshot);
  assert.match(validateAddress(address, null), /TypeId/);
});

test('TypeId options preserve explicit host ordering and timing semantics', () => {
  const typeIds = [36, 1, 21];
  const options = iec104TypeOptions(typeIds);
  assert.deepEqual(options.map(option => option.value), typeIds);
  assert.match(options[0].label, /CP56/);
  assert.match(iec104TypeLabel(2), /CP24/);
  assert.match(iec104TypeLabel(21), /无品质/);
  assert.match(iec104TypeLabel(255), /未知/);
  assert.notEqual(options, iec104TypeOptions(typeIds));
});
