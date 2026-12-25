import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {createHash} from 'node:crypto';
import {drawiconCatalog} from '../features/screens/assets/drawicon-catalog.mjs';
import {kinds, createScene, createElement, validateScene, collectBindings, createHistory, commit, undo, redo,
  moveElements, alignElements, groupElements, ungroupElements, duplicateElements, deleteElements, displayState} from '../features/screens/model.mjs';

const scene = () => createScene('project-1', 'screen-1', '主接线图');
const binding = (overrides = {}) => ({pointId: 'point-1', nodeId: 'node-1', property: 'value', unit: 'A', decimals: 2, states: [], ...overrides});
const current = (value = {kind: 'float64', value: 10.25}, overrides = {}) => ({availability: 'current',
  point: {value, quality: {validity: 'good', freshness: 'fresh', test: false, substituted: false, raw: null},
    sourceTime: {seconds: '1791777600', nanos: 123456789, precision: 'nanosecond', trust: 'trusted'},
    receivedTime: {seconds: '1791777601', nanos: 987654321}, ...overrides}});
const pngBase64 = 'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+/l9sAAAAASUVORK5CYII=';
const resource = () => ({id: 'image-1', mediaType: 'image/png', dataBase64: pngBase64,
  sha256: createHash('sha256').update(Buffer.from(pngBase64, 'base64')).digest('hex')});
const drawiconLabels = [
  ['drawiconSwitch', '开关'], ['drawiconDisconnector', '刀闸'], ['drawiconEarthSwitch', '地刀'],
  ['drawiconTruckSwitch', '小车开关'], ['drawiconBusTieSwitch', '母联开关'],
  ['drawiconYY', 'Y-Y变压器'], ['drawiconYD', 'Y-D变压器'], ['drawiconDD', 'D-D变压器'],
  ['drawiconYYD', 'Y-Y-D变压器'], ['drawiconAutotransformer', '自耦变'],
  ['drawiconPT1', '单相PT'], ['drawiconPT5', '三相PT'],
  ['drawiconCapacitorStar', '星形电容器'], ['drawiconCapacitorDelta', '三角形电容器'],
  ['drawiconSeriesCapacitor', '串联电容器'], ['drawiconSeriesReactor', '串联电抗器'],
  ['drawiconArcSuppressionCoil', '消弧线圈'], ['drawiconLoad', '负荷'],
];

test('blank, electrical and monitor scenes are independent editable configuration with no invented bindings', () => {
  for (const template of ['blank', 'electrical', 'monitor']) {
    const first = createScene('project-1', 'screen-1', '监控图', template);
    assert.deepEqual(validateScene(first), [], template);
    assert.deepEqual(collectBindings(first), []);
    const second = createScene('project-1', 'screen-1', '监控图', template);
    if (first.elements.length) {
      assert.notEqual(first.elements[0].id, second.elements[0].id);
      first.elements[0].text = '已修改';
      assert.notEqual(second.elements[0].text, '已修改');
    }
  }
  assert.throws(() => createScene('p', 's', 'n', 'script'));
});

test('all versioned symbol kinds validate and image resources must be explicitly supplied', () => {
  const value = scene();
  value.resources = [resource()];
  value.elements = kinds.map(({kind}) => ({...createElement(kind, 10, 10), ...(kind === 'image' ? {resourceId: 'image-1'} : {})}));
  assert.deepEqual(validateScene(value), []);
  assert.equal(new Set(value.elements.map(item => item.id)).size, kinds.length);
  assert.throws(() => createElement('html'));
  delete value.elements.find(item => item.kind === 'image').resourceId;
  assert.match(validateScene(value).join('\n'), /resourceId/);
});

test('controlled shape gradients preserve solid fallbacks, JSON import, independent copies and state colors', () => {
  const schema = JSON.parse(readFileSync(new URL('../../contracts/screens/v1/scene.schema.json', import.meta.url), 'utf8'));
  const gradientSchema = schema.properties.elements.items.properties.fillGradient;
  assert.equal(gradientSchema.additionalProperties, false);
  assert.deepEqual(gradientSchema.required, ['direction', 'from', 'to']);
  assert.deepEqual(gradientSchema.properties.direction.enum, ['vertical', 'horizontal', 'diagonal']);
  const value = scene();
  value.elements = ['rectangle', 'roundRectangle', 'polygon', 'ellipse'].flatMap(kind =>
    ['vertical', 'horizontal', 'diagonal'].map(direction => ({...createElement(kind), fill: '#102c4b',
      fillGradient: {direction, from: '#215A8C', to: '#07172d'}})));
  assert.deepEqual(validateScene(value), []);
  assert.deepEqual(collectBindings(value), []);
  const imported = JSON.parse(JSON.stringify(value));
  assert.deepEqual(validateScene(imported), []);
  assert.deepEqual(imported, value);
  const copied = duplicateElements(imported, [imported.elements[0].id]);
  assert.deepEqual(validateScene(copied), []);
  assert.deepEqual(copied.elements.at(-1).fillGradient, imported.elements[0].fillGradient);
  copied.elements.at(-1).fillGradient.from = '#ffffff';
  assert.equal(imported.elements[0].fillGradient.from, '#215A8C');
  assert.equal(copied.elements[0].fillGradient.from, '#215A8C');
  const bound = {...imported.elements[0], binding: binding({property: 'state', unit: '', decimals: 0,
    states: [{value: 'on', color: '#ff4444', label: '已投入'}]})};
  assert.deepEqual(validateScene({...value, elements: [bound]}), []);
  assert.equal(displayState(bound, current({kind: 'doublePoint', value: 'on'})).color, '#ff4444');
  const invalid = displayState(bound, current({kind: 'doublePoint', value: 'on'}, {
    quality: {validity: 'bad', freshness: 'fresh', test: false, substituted: false}}));
  assert.equal(invalid.color, '#64748b');
  assert.equal(invalid.status, 'bad');
  const component = {...value, elements: [], componentTemplates: [{schemaVersion: 1, id: 'gradient-panel',
    name: '静态面板', width: 300, height: 200, elements: [imported.elements[0]], resources: []}]};
  assert.deepEqual(validateScene(component), [], 'component shapes use the same controlled gradient metadata');
});

test('shape gradients reject unsafe keys, non-HEX6 colors, unsupported directions and non-shape kinds', () => {
  const gradient = {direction: 'vertical', from: '#215a8c', to: '#07172d'};
  const rejected = [null, [], 'url(#external)', {}, {from: gradient.from, to: gradient.to},
    {direction: 'vertical', from: gradient.from}, {...gradient, url: 'https://example.invalid/style'},
    {...gradient, direction: 'radial'}, {...gradient, direction: 'VERTICAL'}, {...gradient, direction: true}];
  for (const field of ['from', 'to']) for (const color of ['none', '#fff', '#ffffff80', '#12zz34', 'url(#resource)', 'red', 123456])
    rejected.push({...gradient, [field]: color});
  for (const fillGradient of rejected) {
    const value = {...scene(), elements: [{...createElement('rectangle'), fillGradient}]};
    assert.match(validateScene(value).join('\n'), /fillGradient/, JSON.stringify(fillGradient));
  }
  for (const kind of ['text', 'value', 'indicator', 'breaker', 'wire', 'arc', 'scGateway'])
    assert.match(validateScene({...scene(), elements: [{...createElement(kind), fillGradient: gradient}]}).join('\n'),
      /fillGradient/, kind);
  const missingFallback = {...createElement('rectangle'), fillGradient: gradient};
  delete missingFallback.fill;
  assert.match(validateScene({...scene(), elements: [missingFallback]}).join('\n'), /fill/);
});

test('electrical symbols match the contract enum and start without a binding or resource reference', () => {
  const schema = JSON.parse(readFileSync(new URL('../../contracts/screens/v1/scene.schema.json', import.meta.url), 'utf8'));
  assert.deepEqual(kinds.map(item => item.kind).sort(), [...schema.properties.elements.items.properties.kind.enum].sort());
  const additions = ['earthingSwitch', 'loadSwitch', 'fuse', 'currentTransformer', 'voltageTransformer',
    'threeWindingTransformer', 'capacitor', 'reactor', 'surgeArrester', 'battery', 'acSource', 'dcSource', 'relay', 'terminal', 'junction'];
  const value = scene();
  value.elements = additions.map(kind => createElement(kind, 120, 160));
  assert.deepEqual(validateScene(value), []);
  assert.deepEqual(collectBindings(value), []);
  for (const element of value.elements) {
    assert.equal(element.templateVersion, 1, element.kind);
    assert.equal(element.fill, 'none', element.kind);
    assert.equal(Object.hasOwn(element, 'binding'), false, element.kind);
    assert.equal(Object.hasOwn(element, 'resourceId'), false, element.kind);
    assert.equal(Object.hasOwn(element, 'points'), false, element.kind);
    const withResource = {...scene(), resources: [resource()], elements: [{...element, resourceId: 'image-1'}]};
    assert.match(validateScene(withResource).join('\n'), /只有图片可引用资源/, element.kind);
  }
});

test('redrawn electrical catalog JSON and JavaScript stay identical and expose the contracted built-in library', () => {
  const json = JSON.parse(readFileSync(new URL('../features/screens/assets/drawicon-catalog.json', import.meta.url), 'utf8'));
  assert.deepEqual(drawiconCatalog, json);
  assert.equal(drawiconCatalog.schemaVersion, 1);
  assert.deepEqual(drawiconCatalog.symbols.map(({kind, label}) => [kind, label]), drawiconLabels);
  assert.equal(new Set(drawiconCatalog.symbols.map(item => item.kind)).size, drawiconLabels.length);
  const labels = new Map(kinds.map(({kind, label}) => [kind, label]));
  for (const symbol of drawiconCatalog.symbols) {
    assert.equal(labels.get(symbol.kind), symbol.label);
    assert.equal(symbol.origin, 'redrawn', symbol.kind);
    assert.equal(typeof symbol.sourceName, 'string', symbol.kind);
    assert.ok(symbol.sourceName.length > 0, symbol.kind);
    assert.equal(Object.hasOwn(symbol, 'sourceSha256'), false, symbol.kind);
    assert.match(symbol.geometrySha256, /^[a-f0-9]{64}$/, symbol.kind);
    for (const key of ['x', 'y', 'width', 'height']) {
      assert.equal(Number.isFinite(symbol.viewBox[key]), true, `${symbol.kind}: viewBox.${key}`);
    }
    assert.ok(symbol.viewBox.width > 0 && symbol.viewBox.height > 0, symbol.kind);
    for (const key of ['width', 'height']) {
      assert.ok(Number.isFinite(symbol.defaultSize[key]) && symbol.defaultSize[key] >= 1 && symbol.defaultSize[key] <= 10000,
        `${symbol.kind}: defaultSize.${key}`);
    }
    assert.ok(Array.isArray(symbol.primitives) && symbol.primitives.length > 0, symbol.kind);
    assert.ok(Array.isArray(symbol.terminals) && symbol.terminals.length > 0, symbol.kind);
    const geometryBytes = JSON.stringify({primitives: symbol.primitives, terminals: symbol.terminals});
    assert.equal(createHash('sha256').update(geometryBytes, 'utf8').digest('hex'), symbol.geometrySha256, symbol.kind);
    for (const terminal of symbol.terminals) {
      assert.equal(Number.isFinite(terminal.x) && Number.isFinite(terminal.y), true, symbol.kind);
      assert.ok(terminal.x >= symbol.viewBox.x && terminal.x <= symbol.viewBox.x + symbol.viewBox.width, symbol.kind);
      assert.ok(terminal.y >= symbol.viewBox.y && terminal.y <= symbol.viewBox.y + symbol.viewBox.height, symbol.kind);
      assert.equal(terminal.center, false, symbol.kind);
    }
  }
  assert.equal(drawiconCatalog.symbols.find(symbol => symbol.kind === 'drawiconYYD').terminals.length, 3);
});

test('drawicon scene instances preserve catalog dimensions and stable identities without embedding template internals', () => {
  const value = scene();
  value.elements = drawiconCatalog.symbols.map(symbol => {
    const element = createElement(symbol.kind, 120, 180);
    assert.equal(element.width, symbol.defaultSize.width, symbol.kind);
    assert.equal(element.height, symbol.defaultSize.height, symbol.kind);
    assert.equal(element.templateVersion, 1, symbol.kind);
    assert.equal(element.fill, 'none', symbol.kind);
    for (const field of ['binding', 'resourceId', 'points', 'primitives', 'terminals', 'sourceName', 'sourceSha256', 'geometrySha256', 'origin']) {
      assert.equal(Object.hasOwn(element, field), false, `${symbol.kind}: ${field}`);
    }
    const second = createElement(symbol.kind, 120, 180);
    assert.notEqual(element.id, second.id, symbol.kind);
    second.width += 10;
    assert.equal(element.width, symbol.defaultSize.width, symbol.kind);
    return element;
  });
  assert.deepEqual(validateScene(value), []);
  assert.deepEqual(collectBindings(value), []);
  assert.deepEqual(validateScene(JSON.parse(JSON.stringify(value))), []);
  for (const element of value.elements) {
    for (const field of ['primitives', 'terminals', 'sourceName', 'sourceSha256', 'geometrySha256', 'origin', 'script', 'url']) {
      assert.match(validateScene({...scene(), elements: [{...element, [field]: []}]}).join('\n'), /未知字段/, `${element.kind}: ${field}`);
    }
    assert.match(validateScene({...scene(), resources: [resource()], elements: [{...element, resourceId: 'image-1'}]}).join('\n'),
      /只有图片可引用资源/, element.kind);
    assert.match(validateScene({...scene(), elements: [{...element, points: [{x: 0, y: 0}, {x: 1, y: 1}]}]}).join('\n'),
      /仅连线和多边形支持坐标点/, element.kind);
  }
});

test('validation rejects executable, remote and unsupported fields at every scene level', () => {
  for (const change of [
    value => { value.onclick = 'doControl()'; },
    value => { value.elements[0].url = 'https://example.test/device'; },
    value => { value.elements[0].binding = {...binding(), expression: 'eval(secret)'}; },
    value => { value.elements[0].binding = binding({states: [{value: '1', color: '#ffffff', label: '合', script: 'run()'}]}); },
    value => { value.resources = [{...resource(), url: 'file:///tmp/picture.png'}]; },
  ]) {
    const value = scene(); value.elements = [createElement('breaker')]; change(value);
    assert.match(validateScene(value).join('\n'), /未知字段/);
  }
  const value = scene(); value.elements = [{...createElement('rectangle'), kind: 'foreignObject'}];
  assert.match(validateScene(value).join('\n'), /未知图元类型/);
});

test('scene bounds, counts and required fields follow the checked-in schema', () => {
  const schema = JSON.parse(readFileSync(new URL('../../contracts/screens/v1/scene.schema.json', import.meta.url), 'utf8'));
  for (const key of schema.required) {
    const value = scene(); delete value[key];
    assert.notEqual(validateScene(value).length, 0, key);
  }
  for (const [key, below, above] of [['width', 99, 10001], ['height', 99, 10001], ['gridSize', 0, 101]]) {
    for (const bad of [below, above, NaN, Infinity, '100']) {
      const value = {...scene(), [key]: bad}; assert.notEqual(validateScene(value).length, 0, `${key}: ${bad}`);
    }
  }
  const value = scene();
  value.elements = Array.from({length: schema.properties.elements.maxItems + 1}, () => createElement('text'));
  assert.match(validateScene(value).join('\n'), /2000/);
  value.elements = [createElement('wire')];
  value.elements[0].points = Array.from({length: 129}, () => ({x: 0, y: 0}));
  assert.match(validateScene(value).join('\n'), /128/);
  value.elements[0] = {...createElement('text'), text: '字'.repeat(513)};
  assert.match(validateScene(value).join('\n'), /512/);
  value.elements[0] = {...createElement('rectangle'), x: NaN, rotation: Infinity, layer: 0.5};
  assert.match(validateScene(value).join('\n'), /有限/);
});

test('validation checks repeated IDs, exact bindings, duplicate state values and resource closure', () => {
  const value = scene(); const first = createElement('breaker');
  value.elements = [first, {...first}];
  assert.match(validateScene(value).join('\n'), /图元 ID 重复/);
  value.elements = [{...createElement('image'), resourceId: 'missing'}];
  assert.match(validateScene(value).join('\n'), /资源不存在/);
  value.elements = [{...createElement('value'), binding: {...binding(), states: [
    {value: 'on', color: '#dc2626', label: '合'}, {value: 'on', color: '#16a34a', label: '分'},
  ]}}];
  assert.match(validateScene(value).join('\n'), /状态值重复/);
  delete value.elements[0].binding.nodeId;
  assert.match(validateScene(value).join('\n'), /缺少必需字段/);
});

test('image validation rejects disguised SVG, mismatched MIME, noncanonical and oversized base64', () => {
  for (const image of [
    {...resource(), mediaType: 'image/svg+xml'},
    {...resource(), dataBase64: Buffer.from('<svg onload="run()"/>').toString('base64')},
    {...resource(), mediaType: 'image/jpeg'},
    {...resource(), dataBase64: pngBase64 + '\n'},
    {...resource(), dataBase64: 'a'.repeat(699056)},
    {...resource(), sha256: 'not-a-digest'},
  ]) {
    const value = scene(); value.resources = [image];
    assert.notEqual(validateScene(value).length, 0);
  }
  const value = scene(); value.resources = [resource(), resource()];
  assert.match(validateScene(value).join('\n'), /资源 ID 重复/);
  value.resources = Array.from({length: 4}, (_, index) => ({...resource(), id: `img-${index}`, dataBase64:
    Buffer.concat([Buffer.from('\x89PNG\r\n\x1a\n', 'binary'), Buffer.alloc(500000)]).toString('base64')}));
  assert.match(validateScene(value).join('\n'), /2 MiB/);
});

test('subscription collection deduplicates node and stable logical point together', () => {
  const value = scene();
  value.elements = [binding(), binding(), binding({nodeId: 'node-2'}), binding({pointId: 'point-2'})]
    .map(item => ({...createElement('value'), binding: item}));
  assert.deepEqual(collectBindings(value), [{nodeId: 'node-1', pointId: 'point-1'},
    {nodeId: 'node-2', pointId: 'point-1'}, {nodeId: 'node-1', pointId: 'point-2'}]);
});

test('PNG IHDR and bounded JPEG frame headers reject excessive or missing pixel dimensions', () => {
  const fromBytes = (bytes, mediaType = 'image/png') => ({id: 'image-1', mediaType,
    dataBase64: bytes.toString('base64'), sha256: createHash('sha256').update(bytes).digest('hex')});
  const png = (width, height) => {
    const bytes = Buffer.from(pngBase64, 'base64'); bytes.writeUInt32BE(width, 16); bytes.writeUInt32BE(height, 20); return bytes;
  };
  const jpeg = (width, height) => Buffer.from([0xff, 0xd8, 0xff, 0xe0, 0, 4, 0, 0,
    0xff, 0xc0, 0, 11, 8, height >> 8, height & 255, width >> 8, width & 255, 1, 1, 0x11, 0, 0xff, 0xd9]);
  const check = resource => validateScene({...scene(), resources: [resource]});
  assert.deepEqual(check(fromBytes(png(4096, 4096))), []);
  assert.deepEqual(check(fromBytes(jpeg(4096, 4096), 'image/jpeg')), []);
  for (const [width, height] of [[0, 1], [1, 0], [4097, 1], [1, 4097], [65535, 65535]]) {
    assert.match(check(fromBytes(png(width, height))).join('\n'), /位图尺寸/);
    assert.match(check(fromBytes(jpeg(width, height), 'image/jpeg')).join('\n'), /位图尺寸/);
  }
  const truncated = png(1, 1).subarray(0, 24);
  assert.match(check(fromBytes(truncated)).join('\n'), /图片头/);
  const invalidChunk = png(1, 1); invalidChunk.writeUInt32BE(12, 8);
  assert.match(check(fromBytes(invalidChunk)).join('\n'), /图片头/);
  const missingFrame = Buffer.from([0xff, 0xd8, 0xff, 0xda, 0, 2, 0xff, 0xd9]);
  assert.match(check(fromBytes(missingFrame, 'image/jpeg')).join('\n'), /图片头/);
  const overrun = jpeg(1, 1); overrun.writeUInt16BE(65535, 4);
  assert.match(check(fromBytes(overrun, 'image/jpeg')).join('\n'), /图片头/);
});

test('group edits preserve offsets and copy groups without shared identity or nested mutation', () => {
  const original = scene(); original.elements = [createElement('breaker', 113, 127), createElement('value', 169, 149)];
  const snapshot = structuredClone(original);
  const grouped = groupElements(original, original.elements.map(item => item.id));
  const moved = moveElements(grouped, [grouped.elements[0].id], 11, 15);
  assert.equal(moved.elements[0].x, 120); assert.equal(moved.elements[0].y, 140);
  assert.equal(moved.elements[1].x - moved.elements[0].x, 56);
  assert.equal(moved.elements[1].y - moved.elements[0].y, 22);
  const duplicated = duplicateElements(moved, [moved.elements[0].id]);
  assert.equal(duplicated.elements.length, 4);
  assert.equal(duplicated.elements[2].groupId, duplicated.elements[3].groupId);
  assert.notEqual(duplicated.elements[2].groupId, duplicated.elements[0].groupId);
  assert.notEqual(duplicated.elements[2].id, duplicated.elements[0].id);
  const ungrouped = ungroupElements(duplicated, [duplicated.elements[2].id]);
  assert.equal(Object.hasOwn(ungrouped.elements[2], 'groupId'), false);
  assert.equal(Object.hasOwn(ungrouped.elements[3], 'groupId'), false);
  assert.equal(deleteElements(duplicated, [duplicated.elements[0].id]).elements.length, 2);
  assert.deepEqual(original, snapshot);
  assert.deepEqual(validateScene(duplicated), []);
});

test('alignment moves group bounding boxes together, and deleting one image preserves remaining resource references', () => {
  const value = scene(); value.resources = [resource()];
  const first = {...createElement('text', 30, 20), groupId: 'group-1'};
  const second = {...createElement('text', 60, 80), groupId: 'group-1'};
  const third = createElement('text', 400, 300);
  value.elements = [first, second, third];
  const aligned = alignElements(value, [first.id, third.id], 'right');
  assert.equal(aligned.elements[1].x - aligned.elements[0].x, 30);
  assert.equal(aligned.elements[1].x + aligned.elements[1].width, aligned.elements[2].x + aligned.elements[2].width);
  const images = [1, 2].map(() => ({...createElement('image'), resourceId: 'image-1'})); value.elements = images;
  assert.equal(deleteElements(value, [images[0].id]).resources.length, 1);
  assert.equal(deleteElements(value, images.map(item => item.id)).resources.length, 0);
});

test('undo and redo snapshot binding edits, reset redo after a new edit, and bound memory', () => {
  const value = scene(); value.elements = [{...createElement('value'), binding: binding()}];
  let history = createHistory(value);
  const edited = structuredClone(value); edited.elements[0].binding.pointId = 'point-2';
  history = commit(history, edited); edited.elements[0].binding.pointId = 'outside-mutation';
  assert.equal(history.present.elements[0].binding.pointId, 'point-2');
  history = undo(history); assert.equal(history.present.elements[0].binding.pointId, 'point-1');
  history = redo(history); assert.equal(history.present.elements[0].binding.pointId, 'point-2');
  history = undo(history); history = commit(history, {...history.present, name: '新编辑'});
  assert.equal(history.future.length, 0);
  for (let index = 0; index < 80; index++) history = commit(history, {...history.present, name: `画面 ${index}`});
  assert.equal(history.past.length, 60);
});

test('64-bit and decimal display never coerces exact values through floating point', () => {
  const element = {...createElement('value'), binding: binding()};
  for (const [kind, value] of [['uint64', '18446744073709551615'], ['int64', '-9223372036854775808']]) {
    assert.equal(displayState(element, current({kind, value})).text, `${value} A`);
  }
  assert.equal(displayState(element, current({kind: 'decimal', coefficient: '9007199254740995', scale: 3})).text, '9007199254740.995 A');
  assert.equal(displayState(element, current({kind: 'float64', value: 1.2345})).text, '1.23 A');
  assert.equal(displayState(element, current({kind: 'enumeration', code: '0042'})).text, '0042 A');
  assert.equal(displayState(element, current({kind: 'uint64', value: '-1'})).status, 'unknown');
  const single = {...element, binding: binding({unit: '', states: [{value:'true',label:'合',color:'#ff0000'}]})};
  assert.equal(displayState(single, current({kind:'singlePoint',value:true})).text, '1');
  assert.equal(displayState(single, current({kind:'singlePoint',value:false})).text, '0');
});

test('quality and stale availability override healthy state colors while retaining exact time and last value', () => {
  const element = {...createElement('breaker'), binding: binding({property: 'state', unit: '', states: [{value: 'on', color: '#ff0000', label: '已合闸'}]})};
  const live = current({kind: 'doublePoint', value: 'on'});
  const displayed = displayState(element, live);
  assert.equal(displayed.text, '已合闸'); assert.equal(displayed.color, '#ff0000'); assert.equal(displayed.status, 'current');
  assert.deepEqual(displayed.sourceTime, live.point.sourceTime); assert.deepEqual(displayed.receivedTime, live.point.receivedTime);
  for (const response of [{...live, availability: 'stale'}, current(live.point.value, {quality: {...live.point.quality, validity: 'bad'}}),
    current(live.point.value, {quality: {...live.point.quality, test: true}}), current(live.point.value, {quality: {...live.point.quality, substituted: true}}),
    current(live.point.value, {quality: {...live.point.quality, freshness: 'unknown'}})]) {
    const result = displayState(element, response); assert.equal(result.color, '#64748b'); assert.notEqual(result.status, 'current');
    assert.equal(result.text, '已合闸');
  }
  assert.equal(displayState(element, live, false).status, 'unknown');
  assert.equal(displayState(element, null).text, '—');
  assert.equal(displayState(element, current({kind: 'doublePoint', value: 'intermediate'})).status, 'intermediate');
  assert.equal(displayState(element, current({kind: 'doublePoint', value: 'indeterminate'})).text, '不确定');
  assert.equal(displayState(createElement('text'), live).status, 'static');
});
