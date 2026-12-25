import test from 'node:test';
import assert from 'node:assert/strict';
import {auditEquipment,loadModelPoints} from '../features/screens/equipment-audit.mjs';
import {createScreenClient} from '../features/screens/client.mjs';

const page = {projectId:'P',revisionId:'draft',revisionRowVersion:'9007199254740993'};
const scene = (elements = []) => ({projectId:'P',elements});
const point = (pointId,nodes = ['n1'],props = {}) => ({pointId,name:'相同点名',type:'analog',unit:'kV',nodes,...props});
const row = (points = [],nextAfterPointId = null) => ({schemaVersion:1,...page,points,nextAfterPointId});
const binding = (pointId,nodeId = 'n1') => ({pointId,nodeId,property:'value',unit:'kV',decimals:2,states:[]});
const value = (slotId,binding,id = slotId) => ({id,kind:'value',equipmentId:'D',binding,
  modelRef:{schemaVersion:1,baseline:'0000000000000000',role:'slotValue',slotId}});
const device = (bindings,props = {}) => ({
  equipmentId:'D',configurationStatus:'ready',
  slots:Object.keys(bindings).map(slotId => ({slotId,name:slotId,unit:'kV',allowedPointTypes:['analog'],required:true})),
  pointBindings:Object.entries(bindings).filter(([,pointId]) => pointId)
    .map(([slotId,pointId]) => ({bindingId:slotId,slotId,pointId})),
  ...props
});
function audit(elements,d,points,choices,ids = ['D']) {
  return auditEquipment(scene(elements),{projectId:'P',equipment:[d]},
    new Map(points.map(p => [p.pointId,p])),new Set(ids),choices);
}
const codes = result => result.issues.map(i => i.code);
const slot = (result,id) => result.slots.get('D').get(id);

test('point loader retains only exact authorized IDs after name matches across pages',async () => {
  const calls = [];
  const unrelated = Array.from({length:50},(_,i) => point('a' + String(i).padStart(2,'0'),['wrong'],{name:'wanted'}));
  const client = createScreenClient(page,async url => {
    const query = new URL(url,'http://localhost').searchParams;
    const cursor = query.get('afterPointId');
    calls.push([query.get('search'),cursor]);
    return {ok:true,status:200,json:async () => cursor ? row([point('wanted'),point('wanted2')]) : row(unrelated,'a49')};
  });
  const result = await loadModelPoints(client,page,scene(),[device({a:'wanted',b:'wanted'})]);
  assert.deepEqual([...result.values()],[point('wanted')]);
  assert.deepEqual(calls,[['wanted',null],['wanted','a49']]);
});

test('model loader scopes selected IDs, direct bindings and secondary points of collector members',async () => {
  const source = {...scene([
    {id:'m',groupId:'g',equipmentId:'D',binding:binding('main')},
    {id:'detail',groupId:'g',statusBindings:{alarm:binding('alarm')}},
    {id:'other',binding:binding('unrelated')},
  ]),collector:{devices:[{anchorId:'m',groupId:'g'}]}};
  const requested = [];
  const points = await loadModelPoints({points:async ({search}) => {
    requested.push(search);
    return row([point(search),point('unrelated')]);
  }},page,source,[device({s:'slot',a:'alarm'})]);
  assert.deepEqual(requested.sort(),['alarm','main','slot']);
  assert.deepEqual([...points.keys()].sort(),requested);
});

test('prefix pages resolve adjacent IDs together, missing IDs still require exact searches',async () => {
  const ids = Array.from({length:12},(_,i) => 'pt-' + i);
  const d = device(Object.fromEntries(ids.map(id => [id,id])));
  const queries = [];
  const points = await loadModelPoints({points:async ({search}) => {
    queries.push(search);
    return search === 'pt-' ? row(ids.slice(1).map(id => point(id))) : row();
  }},page,scene(),[d]);
  assert.deepEqual(queries,['pt-','pt-0']);
  assert.equal(points.size,11);
  assert.ok(codes(audit([],d,[...points.values()])).includes('unavailablePoint'));
});

test('only a prefix scan limit permits fallback to narrower exact queries',async () => {
  const ids = Array.from({length:8},(_,i) => 'pt-' + i);
  const d = device(Object.fromEntries(ids.map(id => [id,id])));
  const queries = [];
  const client = {points:async ({search}) => {
    queries.push(search);
    if (search === 'pt-') throw Object.assign(new Error('扫描上限'),{status:503,code:'SCREEN_POINT_SCAN_LIMIT'});
    return row([point(search)]);
  }};
  assert.equal((await loadModelPoints(client,page,scene(),[d])).size,ids.length);
  assert.deepEqual(queries,['pt-',...ids]);
  await assert.rejects(loadModelPoints(client,page,scene(),[device({one:'pt-'})]),/扫描上限/);
});

test('loader checks revision, exact uint64 version, project and monotonic cursor on every page',async () => {
  const d = device({s:'z'});
  for (const delta of [{projectId:'X'},{revisionId:'published'},{revisionRowVersion:'9007199254740992'},{nextAfterPointId:'a'}]) {
    let calls = 0;
    const client = {points:async () => ++calls === 1 ? row([],'a') : {...row(),...delta}};
    await assert.rejects(loadModelPoints(client,page,scene(),[d]),/版本|分页/);
    assert.equal(calls,2);
  }
  await assert.rejects(loadModelPoints({},page,{...scene(),projectId:'X'},[]),/工程/);
  assert.throws(() => auditEquipment(scene(),{projectId:'Q'},new Map(),new Set()),/工程/);
});

test('point queries stop on cancellation or loss of authority and cancel concurrent reads',async () => {
  const d = device(Object.fromEntries('abcdef'.split('').map(k => [k,k])));
  const abort = new AbortController();
  abort.abort();
  await assert.rejects(loadModelPoints({},page,scene(),[d],abort.signal),{name:'AbortError'});
  const pending = [];
  const client = {points:async ({signal,search}) => {
    pending.push(signal);
    if (search === 'a') throw Object.assign(new Error('授权失效'),{status:403});
    return new Promise((_,reject) => signal.addEventListener('abort',() => reject(signal.reason),{once:true}));
  }};
  await assert.rejects(loadModelPoints(client,page,scene(),[d]),{status:403});
  assert.equal(pending.length,4);
  assert.ok(pending.every(signal => signal.aborted));
  const cancel = new AbortController();
  await assert.rejects(loadModelPoints({points:async () => {
    cancel.abort();
    return row([point('a')]);
  }},page,scene(),[d],cancel.signal),{name:'AbortError'});
});

test('loader rejects over-budget selections and searches without a partial point map',async () => {
  const devices = Array.from({length:5},(_,n) =>
    device(Object.fromEntries(Array.from({length:103},(_,i) => [i,'x-' + n + '-' + i]))));
  await assert.rejects(loadModelPoints({},page,scene(),devices),/分批/);
  let calls = 0;
  await assert.rejects(loadModelPoints({points:async () =>
    row([],'a' + String(++calls).padStart(4,'0'))},page,scene(),[device({one:'z'})]),/上限/);
  assert.ok(calls <= 576);
});

test('slot type, unit, availability and required inputs determine safe auto-binding independently',() => {
  const d = device({ok:'ok',bad:'bad',off:'off',unknown:'unknown',needed:null,optional:null},{configurationStatus:'pending'});
  d.slots.at(-1).required = false;
  const result = audit([],d,[point('ok'),point('bad',['n1'],{unit:'V',type:'text'}),point('off',[])]);
  assert.deepEqual(slot(result,'ok'),{point:point('ok'),nodeId:'n1'});
  for (const id of ['bad','off','unknown','needed','optional']) assert.deepEqual(slot(result,id),{});
  assert.deepEqual(codes(result),['notDrawn','pending','slotType','slotUnit','noSource','unavailablePoint','requiredSlot','optionalSlot']);
  assert.equal(result.issues.find(i => i.slotId === 'needed').severity,'error');
  assert.equal(result.issues.find(i => i.slotId === 'optional').severity,'info');
});

test('ambiguous sources require a valid explicit node, preserving each existing valid slot source',() => {
  const d = device({a:'x',b:'x',c:'x'});
  const elements = [value('a',binding('x','n2')),value('b',binding('x','n1'))];
  const points = [point('x',['n1','n2'])];
  assert.deepEqual(slot(audit(elements.slice(0,1),d,points),'c'),{});
  for (const order of [elements,[...elements].reverse()]) {
    const result = audit(order,d,points);
    assert.deepEqual(codes(result),['multipleSources']);
    assert.deepEqual(slot(result,'c'),{});
    const chosen = audit(order,d,points,new Map([['x','n1']]));
    assert.deepEqual(codes(chosen),[]);
    assert.equal(slot(chosen,'a').nodeId,'n2');
    assert.equal(slot(chosen,'b').nodeId,'n1');
    assert.equal(slot(chosen,'c').nodeId,'n1');
  }
  const bad = audit([],d,points,new Map([['x','gone']]));
  assert.ok(codes(bad).includes('invalidChoice'));
  assert.deepEqual(slot(bad,'a'),{});
});

test('manually assigned multi-source bindings are checked without prompting for a new source',() => {
  const d = device({s:'p'});
  const result = audit([{id:'manual',equipmentId:'D',binding:binding('p','n2')}],d,[point('p',['n1','n2'])]);
  assert.deepEqual(result.issues,[]);
  assert.deepEqual(slot(result,'s'),{});
});

test('every associated device is checked even outside the generation selection',() => {
  const d = device({a:'p1',b:'p2',c:'unrequested'});
  const elements = [
    value('a',binding('p2')),
    value('b',binding('p2','stale')),
    value('gone',binding('p1')),
    {id:'manual',equipmentId:'D',statusBindings:{fault:binding('foreign')}},
    {id:'old',equipmentId:'removed'},
  ];
  const result = audit(elements,d,[point('p1'),point('p2')],undefined,[]);
  assert.deepEqual(codes(result),['slotMismatch','invalidSource','missingSlot','foreignPoint','unavailableBinding','missingDevice']);
  assert.equal(result.issues.at(-1).elementId,'old');
  assert.equal(result.issues[0].slotId,'a');
  assert.equal(slot(result,'a').point.pointId,'p1');
});

test('duplicate generated roles are not resolved by input order or by component slot keys',() => {
  const d = device({s:'p'});
  const elements = [value('s',binding('p'),'first'),value('s',binding('p','n2'),'second'),
    {id:'manual',equipmentId:'D',bindingSlot:{key:'component-slot'},binding:binding('p')}];
  const result = audit(elements,d,[point('p',['n1','n2'])]);
  assert.deepEqual(codes(result),['duplicateRole']);
  assert.deepEqual(slot(result,'s'),{});
});

test('collector details inherit ownership, unassigned anchors and incompatible point types are visible',() => {
  const source = {...scene([
    {id:'anchor',equipmentId:'D',groupId:'a'},
    {id:'detail',groupId:'a',binding:binding('p'),statusBindings:{fault:{...binding('p'),property:'state'}}},
    {id:'external',groupId:'a',binding:binding('foreign')},
    {id:'missing',groupId:'b'}
  ]),collector:{devices:[{anchorId:'anchor',groupId:'a'},{anchorId:'missing',groupId:'b',code:'F3'}]}};
  const points = new Map([['p',point('p')],['foreign',point('foreign')]]);
  const result = auditEquipment(source,{projectId:'P',equipment:[device({s:'p'})]},points,new Set());
  assert.deepEqual(codes(result),['missingAnchor','bindingType','foreignPoint']);
  assert.deepEqual(result.issues.map(i => i.elementId),['missing','detail','external']);
});
test('unassociated artwork may reference several devices but it never acquires ownership by point',() => {
  const e = {id:'old',binding:binding('p')};
  const d = device({a:'p'},{name:'主变'});
  const one = audit([e],d,[point('p')]);
  assert.match(one.issues.find(i => i.code === 'unlinked').message,/主变/);
  const many = auditEquipment(scene([e]),{projectId:'P',equipment:[d,{...d,equipmentId:'other'}]},new Map(),new Set());
  assert.match(many.issues[0].message,/多个设备/);
  assert.equal(many.issues[0].equipmentId,'');
  assert.equal(many.issues[0].elementId,'old');
  assert.equal(e.equipmentId,undefined);
});
