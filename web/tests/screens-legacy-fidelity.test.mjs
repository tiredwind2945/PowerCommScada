import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';
import {convertLegacy} from '../features/screens/legacy-import.mjs';
import {createScene,validateScene,collectBindings} from '../features/screens/model.mjs';
import {anchorPosition} from '../features/screens/wire-anchors.mjs';

const input = readFileSync(new URL('../../tests/fixtures/legacy/p4-symbols.g',import.meta.url),'utf8');
const target = createScene('project','target','目标画面','blank');
const svg = body => '<svg viewBox="0 0 500 300">'+body+'</svg>';
const plane = body => '<plane_list><MPlane plane_name="图层"/><region_obj_list>'+body+'</region_obj_list></plane_list>';
const meta = body => '<MCurveMeta><g version="V2.14" logic_width="500" logic_height="300">'+body+'</g></MCurveMeta>';
const position = (e,i) => ({x:e.x+e.points.at(i).x,y:e.y+e.points.at(i).y});
function convert(raw) {
  const result = convertLegacy(raw,target);
  const {scene,report} = result;
  assert.deepEqual(validateScene(scene),[]);
  assert.deepEqual(collectBindings(scene),[]);
  assert.equal(report.geometry+report.approximate+report.placeholders,new Set(report.mappings.map(m => m.index)).size);
  assert.equal(report.mappings.length,scene.elements.length);
  return result;
}

test('G preserves static symbol bounds, scales and source-level fidelity without restoring actions', () => {
  const {scene,report} = convert(input);
  assert.equal(report.skipped,0);
  assert.equal(report.placeholders,3);
  assert.equal(report.approximate,5);
  assert.equal(report.geometry,1);
  assert.equal(report.elements,13);
  const [title,unknown,unknownLabel,known,knownLabel,poke,picture] = scene.elements;
  assert.deepEqual([title.width,title.height],[100,32]);
  assert.equal(unknownLabel.text,'图符占位');
  assert.equal(knownLabel.text,'继保？');
  assert.equal(unknown.groupId,unknownLabel.groupId);
  assert.equal(known.groupId,knownLabel.groupId);
  assert.equal(poke.kind,'rectangle');
  assert.deepEqual([picture.x,picture.y,picture.width,picture.height],[24,180,130,68]);
  assert.equal(scene.resources.length,0);
  assert.doesNotMatch(JSON.stringify({scene,report}),/retired-|\.icn\.g|linkScreenId/);
  assert.equal(convert(input.replace('#A_继保信号.bh.icn.g:A_继保信号','https://example.invalid/继保信号')).report.placeholders,4);
  assert.equal(convert(input.replace(':A_继保信号',':B_继保信号')).report.placeholders,4);
});

test('G line tails require both matching declarations, a reciprocal wire and coincident endpoints', () => {
  for (const tag of ['EnergyConsumer','ACLineEnd']) {
    const raw = input.replace('EnergyConsumer',tag);
    const {scene,report} = convert(raw);
    assert.equal(report.anchors,3);
    assert.equal(report.unattached,1);
    const [lead,tail] = scene.elements.filter(e => e.kind === 'wire');
    const source = report.mappings.find(m => m.tag === tag);
    assert.deepEqual(lead.endAnchor,tail.startAnchor);
    assert.deepEqual(source.startAnchor,tail.startAnchor);
    assert.equal(source.endAnchor,null);
    assert.equal(tail.endAnchor,undefined);
    const breaker = scene.elements.find(e => e.kind === 'breaker');
    assert.equal(breaker.rotation,180);
    assert.deepEqual(anchorPosition(breaker,lead.startAnchor),position(lead,0));
    for (const broken of [raw.replace('node_area="0,1,11"',''), raw.replace('link="0,1,11"',''),
      raw.replace('0,0,10;1,0,12','0,0,10'), raw.replace('250,155 250,240','250,158 250,240'),
      raw.replace('node_area="0,1,11"','node_area="0,0,11"')]) {
      const result = convert(broken);
      assert.equal(result.report.anchors,1);
      assert.equal(result.scene.elements.some(e => e.kind === 'junction'),false);
    }
  }
});

test('G scaled frames and device pin orientation survive without changing a terminal type by caption', () => {
  const {scene} = convert('<G w="300" h="200"><Layer name="层">'+
    '<rect x="10" y="20" w="15" h="30" tfr="rotate(45) scale(2,.5)"/>'+
    '<circle cx="120" cy="85" r="10" tfr="scale(2,3)"/>'+
    '<Terminal x="100" y="20" devref="#避雷器.zd.icn.g:避雷器" tfr="rotate(90) scale(-1,1)"/>'+
    '</Layer></G>');
  const [rect,ellipse,terminal] = scene.elements;
  assert.deepEqual([rect.width,rect.height,rect.rotation],[30,15,45]);
  assert.deepEqual([ellipse.x,ellipse.y,ellipse.width,ellipse.height],[100,55,40,60]);
  assert.deepEqual([terminal.text,terminal.kind,terminal.rotation],['避雷器','terminal',270]);
});

test('MCurveMeta translates cubic groups and trailing segments, preserving the end of each arrow', () => {
  const {scene,report} = convert(meta(plane(
    '<MPolyline m_isBezier="1"><MDrawCore x="100" y="100" m_iGroupID="12"/>'+
      '<MPoint x="0" y="0"/><MPoint x="0" y="-80"/><MPoint x="100" y="-80"/>'+
      '<MPoint x="100" y="0"/><MPoint x="120" y="40"/></MPolyline>'+
    '<MLine LeftArrow="10"><MDrawCore x="260" y="80" m_iGroupID="12" m_bLineRightArrow="1"/>'+
      '<MPoint x="-20" y="0"/><MPoint x="20" y="0"/></MLine>')));
  const [curve,line,first,second] = scene.elements;
  assert.equal(report.anchors,0);
  assert.equal(report.approximate,1);
  assert.deepEqual(position(curve,-1),{x:220,y:140});
  assert.ok(curve.points.length > 6);
  assert.equal(curve.y,40);
  assert.equal(curve.groupId,line.groupId);
  assert.equal(first.kind,'polygon');
  assert.equal(second.groupId,curve.groupId);
  assert.equal(position(first,0).x,236);
  assert.equal(position(second,0).x,284);
});

test('MCurveMeta keeps vertical glyphs, isolated plane groups and inert placeholders for external data', () => {
  const core = '<MDrawCore x="70" y="60" width="60" height="66" m_iGroupID="4"/>';
  const {scene,report} = convert(meta(plane('<MString font_id="1" text="主接线">'+core+'</MString>')+
    plane('<ADVString textString="监视" textColor="#123456">'+core+'</ADVString>'+
      '<ADVString showTime="1" textString="retired-time">'+core+'</ADVString>'+
      '<ADVString jsExpression="retired-function" textString="retired-text">'+core+'</ADVString>'+
      '<MImage filename="retired-image">'+core+'</MImage>'+
      '<MEquipment><MSymbol name="retired-symbol">'+core+'</MSymbol></MEquipment>')));
  const [a,b,c,text,clock,bound] = scene.elements;
  assert.deepEqual([a.text,b.text,c.text],['主','接','线']);
  assert.deepEqual([a.y,b.y,c.y],[27,49,71]);
  assert.equal(a.groupId,b.groupId);
  assert.notEqual(text.groupId,a.groupId);
  assert.deepEqual([text.x,text.y,text.stroke],[70,60,'#123456']);
  assert.equal(clock.text,'时间占位');
  assert.equal(bound.text,'动态文字占位');
  assert.equal(report.placeholders,4);
  assert.doesNotMatch(JSON.stringify({scene,report}),/retired-/);
});

test('SVG samples quadratic, cubic, reflected and rotated arc segments with exact transformed endpoints', () => {
  const {scene,report} = convert(svg('<g fill="none" stroke="blue" transform="translate(20 10)">'+
    '<path d="M10 30 q20 -40 40 0 t40 0 C100 5 110 5 120 30 s20 25 30 0"/>'+
    '<path d="M 30 120 A 40 40 0 0 1 110 120 l10 10"/>'+
    '<path d="M 220 120 a 20 40 30 1 0 40 40"/></g>'));
  assert.equal(report.approximate,3);
  assert.equal(report.skipped,0);
  const [curves,arc,rotated] = scene.elements;
  assert.ok(curves.points.length > 12);
  assert.ok(curves.points.some((_,i) => position(curves,i).y >= 60));
  assert.deepEqual(position(curves,-1),{x:170,y:40});
  assert.deepEqual(position(arc,-1),{x:140,y:140});
  assert.ok(Math.abs(arc.y-90) < .5);
  assert.deepEqual(position(rotated,-1),{x:280,y:170});
  assert.equal(report.anchors,0);
});

test('SVG honors local two-stop gradients and literal class paint only', () => {
  const {scene,report} = convert(svg('<style>.st0 { fill:#abf; stroke:#123; stroke-width:2 }</style>'+
    '<defs><linearGradient id="mix" x1="0" y1="100%" x2="0" y2="0">'+
    '<stop offset="0%" stop-color="#abc"/><stop offset="1" stop-color="red"/></linearGradient></defs>'+
    '<path class="st0" d="M0 0 C0 50 50 50 50 0Z"/>'+
    '<rect width="60" height="40" fill="url(#mix)"/>'+
    '<rect width="30" height="40" fill="url(https://example.invalid/some)"/>'+
    '<text style="opacity:0">hidden</text><style>.x{fill:url(https://example.invalid)}</style>'));
  const [shape,gradient,unsupported] = scene.elements;
  assert.deepEqual([shape.kind,shape.fill,shape.stroke,shape.strokeWidth],['polygon','#aabbff','#112233',2]);
  assert.deepEqual(gradient.fillGradient,{direction:'vertical',from:'#ff0000',to:'#aabbcc'});
  assert.equal(unsupported.fill,'none');
  assert.equal(report.skipped,2);
  assert.doesNotMatch(JSON.stringify({scene,report}),/url\(|example\.invalid|hidden/);
});

test('complex paths are bounded and long contours keep continuity without creating electrical links', () => {
  const points = Array.from({length:256},(_,i)=>i+','+(i%3===0?40:80)).join(' ');
  const {scene,report} = convert(svg('<polyline stroke="red" fill="none" points="'+points+'"/>'+
    '<polygon points="'+points+'"/>'));
  const [a,b,c,d] = scene.elements;
  assert.equal(report.anchors,0);
  assert.deepEqual(position(a,-1),position(b,0));
  assert.deepEqual(position(b,-1),position(c,0));
  assert.equal(c.groupId,a.groupId);
  assert.equal(d.points.length,64);
  assert.equal(report.approximate,1);
  assert.throws(() => convert(svg('<path stroke="black" d="M0 0'+' L1 1'.repeat(4100)+'"/>')),/4096/);
  assert.throws(() => convert(svg('<path d="M0 0 A1 2 3 4 5 6 7"/>')),/可转换/);
});
