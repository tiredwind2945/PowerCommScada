import test from 'node:test';
import assert from 'node:assert/strict';
import {createScene,createElement,deleteElements,duplicateElements,validateScene} from '../features/screens/model.mjs';
import {configureElectrical,portBatch} from '../features/screens/electrical-edit.mjs';
import {ensureSamePorts,reciprocal} from '../features/screens/electrical-model.mjs';
import {resolveComposition} from '../features/screens/scene-composition.mjs';
import {captureComponent} from '../features/screens/components.mjs';
import {serializeSelection} from '../features/screens/editing.mjs';
import {defaultElementBinding} from '../features/screens/monitoring-editor.mjs';

const elem = (id,kind='junction') => ({...createElement(kind),id});
const doc = (id, ...elements) => ({revisionId:'r',revisionRowVersion:'3',rowVersion:'1',
  scene:{...createScene('p',id,id),elements}});
const options = {id:'left',peerId:'right',terminal:0,peerTerminal:1,voltageV:10000};
const pair = () => [doc('main',elem('left','busbar')),doc('child',elem('right'))];
const first = d => d.scene.elements[0];
const source = {role:'source',voltageV:10000,threshold:6,terminal:0};
const client = (...docs) => ({get:async id => docs.find(d => d.scene.screenId === id)});

test('electrical fields are closed, numeric and match catalog pins and ordinary scene scope', () => {
  const [a] = pair();
  const next = configureElectrical(a.scene,'left',source);
  const b = defaultElementBinding(next.elements[0],{pointId:'u',unit:'kV'},'node');
  assert.equal(b.property,'value');
  assert.deepEqual(validateScene(next),[]);
  for (const bad of [null, {...source,extra:false},{...source,threshold:-1},{...source,voltageV:1.25},
    {...source,voltageV:0},{...source,terminal:1},{...source,role:'node'},{...source,role:'link'}])
    assert.ok(validateScene({...a.scene,elements:[{...first(a),electrical:bad}]}).length);
  for (const patch of [{kind:'motor'}, {binding:{...b,property:'state'}},{linkScreenId:'b'}])
    assert.ok(validateScene({...next,elements:[{...next.elements[0],...patch}]}).length);
  assert.throws(() => captureComponent(next,['left'],'a'),/电气角色/);
});

test('pair and unlink return two new drafts, preserve ratings and never bypass locked layers or CAS', () => {
  const [a,b] = pair();
  const [x,y] = portBatch(a,b,options);
  assert.ok(reciprocal(x.scene,first(x),y.scene));
  assert.equal(first(a).electrical,undefined);
  assert.throws(() => ensureSamePorts(a.scene,x.scene),/成对/);
  assert.throws(() => deleteElements(x.scene,['left']),/先解除/);
  assert.throws(() => duplicateElements(x.scene,['left']),/跨图/);
  assert.throws(() => serializeSelection(x.scene,['left']),/跨图/);
  assert.throws(() => portBatch(x,b,options),/占用/);
  for (const patch of [{revisionId:'other'},{revisionRowVersion:'4'},{scene:{...b.scene,projectId:'other'}}])
    assert.throws(() => portBatch(a,{...b,...patch},options),/范围/);
  const [u,v] = portBatch(x,y,{...options,disconnect:true});
  for (const d of [u,v]) {
    assert.equal(first(d).electrical.role,'node');
    assert.equal(first(d).electrical.voltageV,10000);
    assert.equal(first(d).linkScreenId,undefined);
  }
  assert.throws(() => portBatch(u,v,{...options,voltageV:35}),/额定/);
  b.scene.drawingLayers=[{id:'base',name:'端子',hidden:false,locked:true}];
  assert.throws(() => portBatch(a,b,options),/解锁/);
});

test('electrical peer retrieval is independent of remote layout, follows rings once and enforces scope',async () => {
  const [x,y] = portBatch(...pair(),options);
  y.scene.elements.push({...elem('nested','rectangle'),panel:{type:'embed'},linkScreenId:'forbidden'});
  let n=0;
  const result = await resolveComposition(x,{get:async id => {n++;assert.equal(id,'child');return y;}});
  assert.equal(n,1);
  assert.deepEqual([...result.visible],['main']);
  assert.equal(result.documents.length,2);
  const denied = await resolveComposition(x,{get:async () => {throw Object.assign(new Error(),{status:403});}},{partial:true});
  assert.equal(denied.documents.length,1);
  assert.match(denied.issues.get('child'),/受限/);
  await assert.rejects(resolveComposition(x,client({...y,revisionId:'z'})),/修订/);
  first(y).electrical.voltageV=220;
  await assert.rejects(resolveComposition(x,client(y)),/互指|双向/);
});

test('a port chain allows nine unique drawings, rejects ten and checks point totals', async () => {
  const docs = Array.from({length:10},(_,i) => doc('s'+i,elem('left','busbar'),elem('right')));
  for (let i=0;i<8;i++) [docs[i],docs[i+1]]=portBatch(docs[i],docs[i+1],options);
  assert.equal((await resolveComposition(docs[0],client(...docs))).documents.length,9);
  const link = portBatch(docs[8],docs[9],options);
  await assert.rejects(resolveComposition(docs[0],client(...link,...docs)),/9 张/);
  for (let i=0;i<257;i++) docs[i%2].scene.elements.push({...elem('v'+i,'value'),binding:defaultElementBinding(
    {kind:'value'},{pointId:'p'+i},'n')});
  await assert.rejects(resolveComposition(docs[0],client(...docs)),/256/);
});
