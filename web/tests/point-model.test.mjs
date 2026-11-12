import test from 'node:test';
import assert from 'node:assert/strict';
import {defaultHistoryPolicy, defaultInput, defaultPoint, validateHistoryPolicy, validateInput, validatePoint} from '../shared/point-ui/model.mjs';

const input = (overrides = {}) => ({bindingId: 'binding-1', channelId: 'channel-1', ioa: 0, typeId: 1, enabled: true, ...overrides});
const point = (overrides = {}) => ({...defaultPoint(), id: 'point-1', name: '断路器位置', inputs: [input()], ...overrides});

test('defaults allocate independent input and history objects', () => {
  const first = defaultPoint();
  const second = defaultPoint();
  first.inputs[0].enabled = false;
  assert.equal(second.inputs[0].enabled, true);
  assert.equal(defaultInput('analog').typeId, 13);
  assert.equal(defaultInput('double_point').typeId, 3);
  assert.equal(defaultHistoryPolicy().periodicMillis, null);
});

test('every supported historical IEC104 TypeId remains editable', () => {
  for (const [type, typeIds] of Object.entries({single_point: [1, 2, 30], double_point: [3, 4, 31], analog: [9, 10, 11, 12, 13, 14, 21, 34, 35, 36]})) {
    for (const typeId of typeIds) assert.equal(validatePoint(point({type, inputs: [input({typeId})]})), '');
  }
  assert.match(validateInput(input({typeId: 3}), 'single_point'), /不匹配/);
  assert.match(validateInput(input({typeId: 13}), 'text'), /不匹配/);
});

test('double and enum switch meanings require explicit valid source codes',()=>{
 const states={schemaVersion:2,openValue:'on',closedValue:'off',origin:'manual'};
 assert.equal(validatePoint(point({type:'double_point',inputs:[input({typeId:3})],stateSemantics:states})), '');
 assert.match(validatePoint(point({type:'double_point',inputs:[input({typeId:3})],stateSemantics:{...states,openValue:'intermediate'}})),/状态含义/);
 assert.match(validatePoint(point({stateSemantics:states})),/状态含义/);
 assert.equal(validatePoint(point({type:'enumeration',inputs:[],stateSemantics:{...states,openValue:'A',closedValue:'B'}}),{allowEmptyInputs:true}), '');
 assert.match(validatePoint(point({type:'enumeration',inputs:[],stateSemantics:{...states,openValue:'A',closedValue:'A'}}),{allowEmptyInputs:true}),/状态含义/);
});

test('address and binding validation includes disabled references and all 16 rows', () => {
  const inputs = Array.from({length: 16}, (_, index) => input({bindingId: `binding-${index + 1}`, ioa: index, enabled: false}));
  assert.equal(validatePoint(point({inputs})), '');
  assert.match(validatePoint(point({inputs: [...inputs, input({bindingId: 'binding-17', ioa: 17})]})), /16/);
  assert.match(validatePoint(point({inputs: [input(), input({ioa: 2, enabled: false})]})), /ID 重复/);
  assert.match(validatePoint(point({inputs: [input(), input({bindingId: 'other', enabled: false})]})), /地址|重复/);
  for (const ioa of [-1, 16777216, 0.5, '1']) assert.match(validateInput(input({ioa}), 'single_point'), /IOA/);
  assert.equal(validateInput(input({ioa: 16777215}), 'single_point'), '');
});

test('editing may clear sources while creation and unsupported new types stay restricted', () => {
  assert.match(validatePoint(point({inputs: []})), /1–16/);
  assert.equal(validatePoint(point({inputs: []}), {allowEmptyInputs: true}), '');
  assert.equal(validatePoint(point({type: 'counter', inputs: []}), {allowEmptyInputs: true}), '');
  assert.match(validatePoint(point({type: 'counter', inputs: []}), {allowEmptyInputs: true, typeOptions: ['single_point', 'double_point', 'analog']}), /类型/);
});

test('analog bindings preserve integer or float class consistently', () => {
  assert.equal(validatePoint(point({type: 'analog', inputs: [input({typeId: 11}), input({bindingId: 'other', ioa: 2, typeId: 35})]})), '');
  assert.equal(validatePoint(point({type: 'analog', inputs: [input({typeId: 9}), input({bindingId: 'other', ioa: 2, typeId: 36})]})), '');
  assert.match(validatePoint(point({type: 'analog', inputs: [input({typeId: 11}), input({bindingId: 'other', ioa: 2, typeId: 13})]})), /混用/);
});

test('full history fields and decimal versions are retained without mutation', () => {
  const historyPolicy = {...defaultHistoryPolicy(), onValueChange: false, onQualityChange: false, periodicMillis: 250, maximumGapMillis: 2592000000, floatDeadband: 0.125, inputSource: 'events'};
  const original = point({type: 'analog', rowVersion: '9007199254740995', inputs: [input({typeId: 13})], historyPolicy});
  const snapshot = structuredClone(original);
  assert.equal(validatePoint(original), '');
  assert.deepEqual(original, snapshot);
  assert.equal(original.rowVersion, '9007199254740995');
  const omittedSource = {...defaultHistoryPolicy()};
  delete omittedSource.inputSource;
  assert.equal(validateHistoryPolicy(omittedSource, 'single_point'), '');
  assert.equal(Object.hasOwn(omittedSource, 'inputSource'), false);
});

test('history intervals, conditions and deadband match the existing policy constraints', () => {
  for (const periodicMillis of [0, -1, 2592000001, 0.5, '10', undefined]) assert.match(validateHistoryPolicy({...defaultHistoryPolicy(), periodicMillis}, 'analog'), /间隔/);
  assert.match(validateHistoryPolicy({...defaultHistoryPolicy(), onValueChange: false, onQualityChange: false}, 'single_point'), /至少/);
  assert.match(validateHistoryPolicy({...defaultHistoryPolicy(), floatDeadband: 0.1}, 'single_point'), /死区/);
  assert.match(validateHistoryPolicy({...defaultHistoryPolicy(), floatDeadband: Infinity}, 'analog'), /死区/);
  assert.match(validateHistoryPolicy({...defaultHistoryPolicy(), inputSource: 'both'}, 'analog'), /来源/);
});

test('counter entries accept only TI15/TI37 and realtime zero-deadband histories', () => {
  assert.equal(defaultInput('counter').typeId, 15);
  for (const typeId of [15,37]) assert.equal(validatePoint(point({type:'counter',inputs:[input({typeId})],historyPolicy:defaultHistoryPolicy()})), '');
  for (const typeId of [13,16,35,36]) assert.match(validatePoint(point({type:'counter',inputs:[input({typeId})]})), /不匹配/);
  assert.match(validateHistoryPolicy({...defaultHistoryPolicy(),inputSource:'events'},'counter'), /实时增量/);
  assert.match(validateHistoryPolicy({...defaultHistoryPolicy(),floatDeadband:1},'counter'), /死区/);
  assert.match(validateInput(input({typeId:15}),'analog'), /不匹配/);
});

test('单点状态文字要求两个明确值，非单点不得配置',()=>{
 const mapping={schemaVersion:1,falseText:'未断线',trueText:'断线'};
 assert.equal(validatePoint(point({stateSemantics:mapping})), '');
 for(const invalid of [{...mapping,falseText:'  '},{...mapping,trueText:'x'.repeat(65)},{...mapping,schemaVersion:2}]) assert.match(validatePoint(point({stateSemantics:invalid})),/状态含义/);
 assert.match(validatePoint(point({type:'analog',inputs:[input({typeId:13})],stateSemantics:mapping})),/状态含义/);
});

test('状态含义拒绝控制字符和超长编码',()=>{
 assert.match(validatePoint(point({stateSemantics:{schemaVersion:1,falseText:'正\n常',trueText:'告警'}})),/状态含义/);
 assert.match(validatePoint(point({stateSemantics:{schemaVersion:1,falseText:'正常',trueText:'告警',origin:'default',ruleVersion:'bad\u007f',category:'alarm'}})),/状态含义/);
});
