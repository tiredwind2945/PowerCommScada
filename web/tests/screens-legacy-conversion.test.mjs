import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';
import {convertLegacy} from '../features/screens/legacy-import.mjs';
import {validateScene,createScene,collectBindings} from '../features/screens/model.mjs';
import {anchorPosition} from '../features/screens/wire-anchors.mjs';

const target = createScene('example','target','目标画面','electrical');
const fixture = name => readFileSync(new URL('../../tests/fixtures/legacy/'+name,import.meta.url));
const convert = input => convertLegacy(input,target);
const svg = body => '<svg viewBox="0 0 300 150">'+body+'</svg>';
const rect = '<rect x="15" y="20" width="40" height="20"/>';
const feeder = fixture('feeder.g').toString();

test('G maps reciprocal pin declarations even when a referenced symbol follows the wire', () => {
  const before = structuredClone(target);
  const {scene,report} = convert(feeder);
  assert.deepEqual(target,before);
  assert.deepEqual(validateScene(scene),[]);
  assert.equal(scene.screenId,target.screenId);
  assert.equal(scene.name,target.name);
  assert.equal(scene.projectId,target.projectId);
  assert.equal(scene.elements.length,24);
  assert.equal(report.anchors,12);
  assert.equal(report.wires,6);
  assert.equal(report.skipped,0);
  assert.deepEqual(scene.drawingLayers.map(l => l.name),['母线与标注','一次设备']);
  assert.equal(scene.background,'#f8fafd');
  assert.deepEqual(collectBindings(scene),[]);
  assert.equal(scene.elements.filter(e => e.kind === 'value' && e.text === '—').length,3);
  assert.ok(!JSON.stringify({scene,report}).includes('2010'));
  const byId = new Map(scene.elements.map(e => [e.id,e]));
  const [first] = scene.elements.filter(e => e.kind === 'wire');
  assert.deepEqual(anchorPosition(byId.get(first.startAnchor.elementId),first.startAnchor),{x:180,y:98});
  assert.equal(first.endAnchor.terminal,1);
  assert.deepEqual(anchorPosition(byId.get(first.endAnchor.elementId),first.endAnchor),{x:180,y:158});
  assert.equal(byId.get(first.endAnchor.elementId).kind,'breaker');
});

test('G missing or ambiguous links never connect by geometric coincidence', () => {
  const noBackref = convert(feeder.replace('0,1,501;1,0,601','1,0,601'));
  assert.ok(noBackref.report.issues.some(e => e.reason.includes('双向')));
  assert.equal(noBackref.report.anchors,11);
  const duplicate = convert(feeder.replace('id="202"','id="201"'));
  assert.ok(duplicate.report.issues.some(e => e.reason.includes('重复')));
  assert.equal(duplicate.report.anchors,8);
  const moved = convert(feeder.replace('180,98 180,158','180,95 180,158'));
  assert.equal(moved.report.anchors,11);
});

test('G retains branched connections only when wire endpoints refer to one another in both directions', () => {
  const input = '<G w="500" h="300"><Layer name="层">'+
    '<ConnectLine id="1" d="10,80 100,80" link="1,0,2;1,0,3"/>'+
    '<ConnectLine id="2" d="100,80 300,80" link="0,1,1"/>'+
    '<ConnectLine id="3" d="100,80 100,230" link="0,1,1"/></Layer></G>';
  const {scene,report} = convert(input);
  const [a,b,c,dot] = scene.elements;
  assert.equal(dot.kind,'junction');
  assert.deepEqual(a.endAnchor,{elementId:dot.id,terminal:1});
  assert.deepEqual(a.endAnchor,b.startAnchor);
  assert.deepEqual(a.endAnchor,c.startAnchor);
  assert.equal(report.anchors,3);
  assert.equal(convert(input.replace('100,80 300,80','100,90 300,80')).report.anchors,0);
});

test('GBK G pages use the declared encoding and static objects retain their sizes', () => {
  const src = Buffer.concat([Buffer.from('<?xml version="1.0" encoding="GBK"?><G w="400" h="260"><Layer name="A"><Text x="80" y="20" ts="'),
    Buffer.from([0xd6,0xd0,0xce,0xc4]),Buffer.from('"/><ellipse cx="100" cy="110" rx="40" ry="25" lc="80"/></Layer></G>')]);
  const {scene} = convert(src);
  assert.equal(scene.elements[0].text,'中文');
  const {x,y,width,height,stroke} = scene.elements[1];
  assert.deepEqual([x,y,width,height,stroke],[60,85,80,50,'#505050']);
  assert.throws(() => convert(Buffer.from([0xff,0xfe])),/编码/);
  assert.throws(() => convert('<?xml version="1.0" encoding="ISO-8859-1"?>'+feeder),/UTF-8/);
});

test('MCurveMeta V2.14 keeps plane order, sorts z, decodes relative centers and reports uncertain links', () => {
  const input = fixture('diagram.xml').toString();
  const {scene,report} = convert(input);
  assert.equal(scene.background,'#f7fafd');
  assert.deepEqual(scene.elements.map(e => e.kind),['rectangle','text','busbar','wire','ellipse']);
  assert.equal(report.anchors,0);
  assert.equal(report.unattached,2);
  assert.ok(report.issues.some(e => e.reason.includes('节点号')));
  const wire = scene.elements[3];
  assert.deepEqual([wire.x,wire.y,wire.points.at(-1)],[300,104,{x:0,y:80}]);
  const absolute = convert(input.replace('m_bAbsFlag="0"','m_bAbsFlag="1"'));
  assert.equal(absolute.scene.elements[3].x,0);
  assert.equal(absolute.scene.elements[3].y,-40);
  assert.equal(convert(input.replace('showing="1"','showing="0"')).scene.elements.length,2);
  assert.throws(() => convert(input.replace('V2.14','V3.1')),/V2.14/);
});

test('SVG imports nested groups, inherited paint, viewBox translation and split straight subpaths', () => {
  const {scene,report} = convert(fixture('diagram.svg'));
  assert.equal(report.format,'SVG');
  assert.equal(scene.width,480);
  const wires = scene.elements.filter(e => e.kind === 'wire');
  assert.equal(wires.length,5);
  assert.deepEqual([wires[0].x,wires[0].y,wires[0].width],[30,74,420]);
  assert.ok(wires.every(e => e.stroke === '#23589a' && e.groupId === wires[0].groupId));
  assert.equal(report.unattached,10);
  const {scene:extra} = convert(svg('<g transform="translate(10,20) scale(2)"><path d="M1 1 l8 0 v8 Z" fill="#bad"/>'+
    '<text x="0" y="35">A &amp; B &#x4e2d;</text></g>'));
  assert.equal(extra.elements[0].kind,'polygon');
  assert.equal(extra.elements[0].fill,'#bbaadd');
  assert.equal(extra.elements[0].x,12);
  assert.equal(extra.elements[1].text,'A & B 中');
});

test('unsupported geometry and external image references never enter converted scene or report', () => {
  const {scene,report} = convert(svg(rect+'<path d="M0 0 C1 2 3 4 5 6"/><image href="https://example.invalid/sample"/>'+
    '<text display="none">hidden</text><style>body { color: red }</style>'));
  assert.equal(report.skipped,4);
  assert.equal(scene.elements.length,1);
  assert.equal(scene.resources.length,0);
  assert.doesNotMatch(JSON.stringify({scene,report}),/example\.invalid|hidden|body \{/);
});

test('invalid XML, executable content and unbounded inputs fail before application', () => {
  for (const content of ['<script/>','<foreignObject/>','<svg:onload onload="x"/>','<g onclick="x"/>',
    '<?xml-stylesheet href="a"?>','<!DOCTYPE svg>','<!ENTITY x "a">','<text>&unknown;</text>','<g a="a" a="b"/>',
    '<g></svg>', '<!--', '<g>'.repeat(33)+'</g>'.repeat(33)])
    assert.throws(() => convert(svg(rect+content)));
  assert.throws(() => convert(svg(rect.repeat(2001))),/2000/);
  assert.throws(() => convert('a'.repeat(2097153)),/2 MiB/);
  assert.throws(() => convert(svg('<path d="M0 0 C1 2 3 4 5 6"/>')),/可转换/);
  assert.throws(() => convert('<x/>'),/仅接受/);
  assert.throws(() => convert(svg('<line x1="NaN"/>')),/坐标/);
});

test('G terminals use the actual horizontal terminal axis and retain two explicitly declared connections', () => {
  const {scene,report} = convert('<G w="280" h="150"><Layer name="单线">'+
    '<Terminal id="7" x="100" y="60" node_area="0,1,8;1,0,9"/>'+
    '<ConnectLine id="8" x1="20" y1="60" x2="100" y2="60" link="1,0,7"/>'+
    '<ConnectLine id="9" x1="124" y1="60" x2="180" y2="60" link="0,1,7"/></Layer></G>');
  assert.equal(report.anchors,2);
  const [pin,a,b] = scene.elements;
  assert.equal(pin.kind,'terminal');
  assert.deepEqual(anchorPosition(pin,a.endAnchor),{x:100,y:60});
  assert.deepEqual(anchorPosition(pin,b.startAnchor),{x:124,y:60});
  assert.deepEqual(validateScene(scene),[]);
});
