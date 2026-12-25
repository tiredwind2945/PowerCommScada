import assert from 'node:assert/strict';
import test from 'node:test';
import {createElement, createScene, validateScene} from '../features/screens/model.mjs';
import {elementBounds} from '../features/screens/geometry.mjs';
import {wirePath, connectPorts} from '../features/screens/wiring.mjs';
import {routeWire} from '../features/screens/wire-routing.mjs';
import {createScreenTemplatePack} from '../features/screens/screen-templates.mjs';

const at = (x,y) => ({x,y});
const sceneWith = (...elements) => ({...createScene('example','route','避障测试'),width:600,height:400,elements});
const shape = (id, kind, x, y, width, height, options) => ({...createElement(kind, x, y),id,width,height,...options});
const line = (start, end) => ({...createElement('wire'),...wirePath(start, end)});
const connected = (...args) => ({...createElement('wire'), ...connectPorts(...args)});
const world = wire => wire.points.map(p => at(wire.x + p.x, wire.y + p.y));

function verifyRoute(scene, original, routed, obstacles = [], clearance = 8) {
  const {width, height, points} = routed;
  assert.deepEqual({...original,width,height,points},routed);
  assert.equal(routed.kind, 'wire');
  assert.deepEqual(points[0],original.points[0]);
  assert.deepEqual(points.at(-1),original.points.at(-1));
  assert.ok(points.length <= 128 && points.length >= 2);
  const path = world(routed);
  for (const [i,b] of path.entries()) {
    assert.ok(b.x >= 0 && b.y >= 0 && b.x <= scene.width && b.y <= scene.height);
    if (!i) continue;
    const a = path[i-1];
    assert.ok((a.x === b.x) !== (a.y === b.y), 'expected nonempty orthogonal segments');
    for (const element of obstacles) {
      const box = elementBounds(element);
      assert.ok(Math.max(a.x,b.x) <= box.left-clearance+1e-7 || Math.min(a.x,b.x) >= box.right+clearance-1e-7
        || Math.max(a.y,b.y) <= box.top-clearance+1e-7 || Math.min(a.y,b.y) >= box.bottom+clearance-1e-7,
      'wire crosses ' + element.id);
    }
  }
}

test('an uncommitted route avoids a rotated device and a hidden locked object, leaving both inputs intact', () => {
  const a = shape('a','breaker',120,146,70,100,{rotation:36});
  const b = shape('b','rectangle',310,160,100,160,{drawingLayerId:'off'});
  const scene = {...sceneWith(a,b),drawingLayers:[{id:'base',name:'底层',hidden:false,locked:false},
    {id:'off',name:'锁定',hidden:true,locked:true}]};
  const wire = line(at(540.25,200.5),at(30.75,200.5)), before = structuredClone({scene,wire});
  const routed = routeWire(scene,wire,{clearance:12});
  assert.ok(routed.points.length >= 4);
  verifyRoute(scene,wire,routed,[a,b],12);
  assert.deepEqual({scene,wire},before);
  assert.deepEqual(routeWire(scene,wire,{clearance:12}),routed);
  assert.deepEqual(validateScene({...scene,elements:[a,b,routed]}),[]);
});

test('directional terminals leave the correct side, turn around the host and enter the destination from above', () => {
  const left = shape('a','breaker',60,100,40,80,{rotation:90});
  const right = shape('b','transformer',380,220,70,80);
  const wire = connected(left,1,right,1);
  const scene = sceneWith(left,right,wire);
  const routed = routeWire(scene,wire), path = world(routed);
  verifyRoute(scene,wire,routed);
  assert.equal(path[1].y,path[0].y);
  assert.ok(path[1].x >= elementBounds(left).right + 8);
  assert.equal(path.at(-2).x,path.at(-1).x);
  assert.ok(path.at(-2).y <= right.y - 8);
  assert.deepEqual(validateScene({...scene,elements:[left,right,routed]}),[]);
  const backwards = connected(left,2,right,1);
  const second = world(routeWire(scene,backwards));
  assert.ok(second[1].x <= elementBounds(left).left - 8);
});

test('junctions are obstacles except at an explicit anchor, and a bus can use either normal', () => {
  const joint = shape('j','junction',295,195,10,10);
  const bus = shape('bus','busbar',40,80,460,8);
  const wire = connected(bus,.5,joint,1), scene = sceneWith(bus,joint);
  const routed = routeWire(scene,wire);
  verifyRoute(scene,wire,routed);
  const path = world(routed);
  assert.ok(path[1].y >= bus.y + bus.height + 8);
  assert.deepEqual(path.at(-1),at(300,200));
  const barrier = shape('block','breaker',256,92,30,40);
  const other = sceneWith(bus,joint,barrier);
  const alternate = routeWire(other,wire);
  assert.ok(world(alternate)[1].y <= bus.y-8);
  verifyRoute(other,wire,alternate,[barrier]);
  const through = line(at(20,200),at(560,200));
  const around = routeWire(scene,through);
  verifyRoute(scene,through,around,[joint,bus]);
  assert.equal(around.startAnchor,undefined);
  assert.equal(around.endAnchor,undefined);
});

test('crossing lines, page backgrounds and decorative rules do not create extra bends or implicit references', () => {
  const crossing = line(at(240,0),at(240,400));
  const backdrop = shape('bg','rectangle',0,0,600,400);
  const decoration = shape('rule','rectangle',150,0,2,400,{stroke:'none'});
  const plain = line(at(20,180),at(540,180));
  const scene = sceneWith(backdrop,decoration,crossing,plain);
  assert.deepEqual(routeWire(scene,plain),plain);
  assert.deepEqual(crossing.points,[at(0,0),at(0,400)]);
});

test('keepBends routes each leg through the original turns and refuses an occupied waypoint', () => {
  const block = shape('box','rectangle',150,120,60,100);
  const scene = sceneWith(block);
  const wire = {...line(at(50,300),at(540,300)),points:[at(0,0),at(0,-150),at(490,-150),at(490,0)]};
  const routed = routeWire(scene,wire,{keepBends:true});
  verifyRoute(scene,wire,routed,[block]);
  assert.deepEqual(routed.points.filter(p => p.y === -150 && (p.x === 0 || p.x === 490)),wire.points.slice(1,3));
  assert.equal(routeWire(scene,wire).points.length,2);
  assert.throws(() => routeWire(scene,{...wire,points:[at(0,0),at(125,-150),at(490,0)]},{keepBends:true}),/折点/);
});

test('no off-page bypass, stale pin, invalid input or over-budget result is accepted', () => {
  const wall = shape('wall','rectangle',240,0,80,400);
  const plain = line(at(20,190),at(530,190));
  assert.throws(() => routeWire(sceneWith(wall),plain),/通路/);
  assert.throws(() => routeWire(sceneWith(),{...plain,rotation:30}),/旋转/);
  assert.throws(() => routeWire(sceneWith(),{...plain,startAnchor:{elementId:'lost',terminal:1}}),/接点/);
  assert.throws(() => routeWire(sceneWith(),plain,{clearance:-1}),/净距/);
  assert.throws(() => routeWire(sceneWith(),line(at(-10,50),at(30,50))),/画布/);
  assert.throws(() => routeWire(sceneWith(...Array(2001).fill(wall)),plain),/2000/);
  assert.throws(() => routeWire(sceneWith(),{...plain,points:Array(129).fill(at(0,0))}),/128/);
  const steps = Array.from({length:70},(_,i) => at(i*5,i%2?5:0));
  assert.throws(() => routeWire(sceneWith(),{...plain,points:steps},{keepBends:true}),/128/);
});

test('a compressed coordinate budget never skips collision tests against the last object', () => {
  const blockers = Array.from({length:1998},(_,i) => shape('p'+i,'indicator',30+i/10,180+i/200,1,30));
  blockers.push(shape('wall','rectangle',300,0,20,400));
  const wire = line(at(10,200),at(530,200)), scene = sceneWith(...blockers,wire);
  assert.throws(() => routeWire(scene,wire),/通路/);
  assert.throws(() => routeWire(scene,line(at(10,20),at(20,20))),/2000/);
});

test('alternating obstructions force a multi-turn route, while duplicate legacy endpoint vertices are harmless', () => {
  const gates = [
    shape('a','rectangle',120,0,60,280),
    shape('b','rectangle',240,120,60,280),
    shape('c','rectangle',360,0,60,280),
  ];
  const scene = sceneWith(...gates), wire = line(at(20,180),at(540,180));
  wire.points.unshift(at(0,0));
  const result = routeWire(scene,wire,{keepBends:true});
  verifyRoute(scene,wire,result,gates);
  assert.ok(result.points.length >= 8);
});

test('built-in electrical templates retain their diagram references and validate after routing', () => {
  const pack = createScreenTemplatePack('project','main','集控','central');
  for (const scene of [createScene('project','example','接线','electrical'),
    ...pack.scenes.filter(s => /-(hv110|mv10)$/.test(s.screenId))]) {
    const elements = scene.elements.map(e => e.startAnchor && e.endAnchor ? routeWire(scene,e) : e);
    assert.deepEqual(validateScene({...scene,elements}),[]);
  }
});
