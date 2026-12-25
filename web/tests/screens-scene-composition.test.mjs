import {test} from 'node:test';
import assert from 'node:assert/strict';
import {createScene, createElement, validateScene, duplicateElements, deleteElements} from '../features/screens/model.mjs';
import {serializeSelection, pasteSelection} from '../features/screens/editing.mjs';
import {captureComponent, instantiateComponent, validateComponent} from '../features/screens/components.mjs';
import {mergeMasterInstance} from '../features/screens/master-merge.mjs';
import {captureStyle} from '../features/screens/paint-tools.mjs';
import {selectionCapabilities} from '../features/screens/symbol-capabilities.mjs';
import {arrayCopy, defaultArrayOptions} from '../features/screens/array-copy.mjs';
import {generateCollectorPack, sampleCollectorRows} from '../features/screens/collector-generator.mjs';
import {resolveComposition, embeds} from '../features/screens/scene-composition.mjs';

const binding = (pointId, property = 'value') => ({nodeId:'node',pointId,property,unit:'',decimals:0,states:[]});
const rectangle = props => ({...createElement('rectangle'),...props});
const history = (minutes = 60) => rectangle({panel:{type:'history',minutes}});
const alarms = (severity = 'all', rows = 5) => rectangle({panel:{type:'alarms',severity,rows,unconfirmed:true}});
const embed = linkScreenId => rectangle({panel:{type:'embed'},linkScreenId});
const drawing = (id, ...elements) => ({...createScene('p',id,id),elements});
const document = (id,...elements) => ({scene:drawing(id,...elements),revisionId:'rev',revisionRowVersion:'6',rowVersion:'2'});
const read = records => ({get:async id => records[id]});
const rule = (source = 'primary', elementId) => ({match:'all',effect:'highlight',color:'#3377aa',text:'',
  conditions:[{source,op:'eq',value:'1',...(elementId ? {elementId} : {})}]});
const reject = item => assert.ok(validateScene(drawing('parent',item)).length,JSON.stringify(item));

test('panel shapes and references are closed, typed and independent of the existing live trend', () => {
  for (const minutes of [15,60,360,1440])
    assert.deepEqual(validateScene(drawing('parent',history(minutes),{...history(minutes),binding:binding('power')})),[]);
  for (const level of ['all','critical','major','warning','information','unclassified'])
    assert.deepEqual(validateScene(drawing('parent',alarms(level,1),alarms(level,12),embed('child'),createElement('trend'))),[]);
  for (const item of [
    history(0),history('60'),history(120),alarms('high'),alarms('constructor'),alarms('all',0),alarms('all',13),alarms('all',2.1),
    rectangle({panel:null}),rectangle({panel:[]}),rectangle({panel:{type:'toString'}}),rectangle({panel:{type:'embed'}}),
    {...alarms(),panel:{...alarms().panel,unconfirmed:1}}, {...history(),panel:{...history().panel,url:'/other'}},
    {...embed('child'),panel:{type:'embed',nodeId:'other'}},embed('parent'), {...history(),linkScreenId:'child'},
    {...alarms(),linkScreenId:'child'}, {...alarms(),binding:binding('alarm')}, {...embed('child'),binding:binding('child-value')},
    {...history(),binding:binding('qf','state')}, {...history(),kind:'trend'}, {...history(),rotation:90},
    {...history(),statusBindings:{trip:binding('trip','state')}}, {...history(),equipmentId:'device'},
    {...history(),displayRules:[rule()]}, {...history(),bindingSlot:{key:'u',label:'电压',unit:'V',decimals:1,property:'value'}},
    {...history(),fillGradient:{direction:'vertical',from:'#333333',to:'#000000'}}
  ]) reject(item);
});

test('panel quotas are inclusive and prevent duplication across an existing limit', () => {
  for (const [make,count] of [[() => history(),4],[() => alarms(),2],[() => embed('b'),4]]) {
    const s = drawing('a', ...Array.from({length:count},make));
    assert.deepEqual(validateScene(s),[]);
    assert.match(validateScene({...s,elements:[...s.elements,make()]}).join(), /最多放置/);
    assert.throws(() => duplicateElements(s,[s.elements[0].id]),/最多放置/);
    assert.equal(s.elements.length,count);
  }
  const s = drawing('a',embed('b'));
  const copy = duplicateElements(s,[s.elements[0].id]);
  assert.deepEqual(embeds(copy).map(e => e.linkScreenId),['b','b']);
  assert.throws(() => serializeSelection(s,[s.elements[0].id]),/子画面引用/);
  assert.throws(() => arrayCopy(s,[s.elements[0].id]),/运行面板/);
});

test('navigation, collector and template scopes reject runtime-only dependencies', () => {
  const collector = generateCollectorPack({projectId:'p',prefix:'feed',stationName:'站',rows:sampleCollectorRows().slice(0,1),source:'configured'}).scenes[0];
  assert.deepEqual(validateScene(collector),[]);
  const nav = {...createElement('text'),groupId:'menu',text:'站内',linkScreenId:'child'};
  const shell = {...drawing('parent',nav),navigation:{placement:'bottom',groupId:'menu'}};
  assert.deepEqual(validateScene(shell),[]);
  for (const item of [history(),alarms(),embed('child'),rectangle({displayRules:[rule()]})]) {
    assert.match(validateScene({...collector,elements:[...collector.elements,item]}).join(),/集电图/);
    assert.match(validateScene({...shell,elements:[nav,{...item,groupId:'menu'}]}).join(),/底部导航/);
    const template = {id:'t',schemaVersion:1,name:'模板',width:240,height:180,elements:[item],resources:[]};
    assert.match(validateComponent(template).join(),/组件模板不能保存/);
  }
  const s = drawing('parent',history());
  assert.throws(() => captureComponent(s,[s.elements[0].id],'曲线'),/运行面板/);
});

test('each document is read once even when a subtree is drawn twice, regular links do not open descendants', async () => {
  const meter = () => rectangle({binding:binding('a'),statusBindings:{trip:binding('trip','state')}});
  const root = document('root',embed('branch'),embed('branch'),meter(),meter());
  const branch = document('branch',embed('leaf'),history(),meter());
  const leaf = document('leaf',alarms(),rectangle({linkScreenId:'root'}));
  const calls = [], controller = new AbortController();
  const client = {get:async (id,published,signal) => {
    calls.push(id);
    assert.equal(published,true);
    assert.equal(signal,controller.signal);
    return {branch,leaf}[id];
  }};
  const result = await resolveComposition(root,client,{published:true,signal:controller.signal});
  assert.deepEqual(calls,['branch','leaf']);
  assert.deepEqual(result.documents,[root,branch,leaf]);
  assert.equal(result.children,4);
  assert.equal(result.histories,1);
  assert.equal(result.alarms,1);
  assert.equal(result.points,4,'the same point counts once per independently subscribed screen');
  assert.equal(result.issues.size,0);
});

test('an already-read subtree is still checked on every path for cycles, depth and repeated placements', async () => {
  const root = document('root',embed('a'));
  await assert.rejects(resolveComposition(root,read({a:document('a',embed('b')),b:document('b',embed('root'))}),{partial:true}),/循环嵌入/);
  const cached = document('root',embed('a'),embed('c'));
  const deep = {a:document('a',embed('b')),b:document('b'),c:document('c',embed('a'))};
  await assert.rejects(resolveComposition(cached,read(deep)),/最多 3 层/);
  const branch = document('a',embed('b'));
  const placements = document('root',embed('a'),embed('a'),embed('a'),embed('a'));
  assert.equal((await resolveComposition(placements,read({a:branch,b:document('b')}))).children,8);
  branch.scene.elements.push(embed('b'));
  await assert.rejects(resolveComposition(placements,read({a:branch,b:document('b')})),/8 个子画面/);
});

test('composition rejects mismatched project, screen, revision and draft versions even for partial loading', async () => {
  const root = document('root',embed('child'));
  for (const child of [document('other'),{...document('child'),revisionId:'other'},
    {...document('child'),scene:{...drawing('child'),projectId:'other'}}])
    await assert.rejects(resolveComposition(root,read({child}),{published:true,partial:true}),/范围或修订/);
  const changed = {...document('child'),revisionRowVersion:'7'};
  await assert.rejects(resolveComposition(root,read({child:changed})),/范围或修订/);
  const special = {...document('child'),scene:{...drawing('child'),collector:{}}};
  await assert.rejects(resolveComposition(root,read({child:special})),/集电专图/);
});

test('access denial leaves no child data and does not prevent authorized siblings in partial mode', async () => {
  const root = document('root',embed('child'),embed('denied'),embed('denied'),embed('offline'));
  const child = document('child',history());
  const calls = [];
  const client = {get:async id => {
    calls.push(id);
    if (id === 'child') return child;
    throw Object.assign(new Error('server detail'),{status:id === 'denied' ? 403 : 503});
  }};
  const result = await resolveComposition(root,client,{published:true,partial:true});
  assert.deepEqual(result.documents,[root,child]);
  assert.deepEqual(calls,['child','denied','offline']);
  assert.match(result.issues.get('denied'),/受限/);
  assert.match(result.issues.get('offline'),/不可用/);
  assert.equal(result.children,4);
  await assert.rejects(resolveComposition(root,client),{status:403});
  await assert.rejects(resolveComposition(root,{get:async () => {throw Object.assign(new Error(),{status:401});}},
    {published:true,partial:true}),{status:401});
  const controller = new AbortController();
  const cancelled = {get:async () => {controller.abort();return child;}};
  await assert.rejects(resolveComposition(root,cancelled,{partial:true,signal:controller.signal}),/取消/);
});

test('aggregate limits cover primary and status point subscriptions across authorized drawings', async () => {
  const meters = Array.from({length:255},(_,i) => rectangle({binding:binding('p-' + i)}));
  const root = document('root',embed('branch'),...meters);
  const branch = document('branch',rectangle({binding:binding('p-0')}));
  assert.equal((await resolveComposition(root,read({branch}))).points,256);
  branch.scene.elements[0].statusBindings = {trip:binding('trip','state')};
  for (const s of [root,branch]) assert.deepEqual(validateScene(s.scene),[]);
  await assert.rejects(resolveComposition(root,read({branch}),{partial:true}),/256 个订阅点/);
});

test('history and alarm requests have independent graph-wide limits', async () => {
  const root = document('root',embed('branch'),history(),history(),alarms());
  const branch = document('branch',history(),history(),alarms());
  const stats = await resolveComposition(root,read({branch}));
  assert.equal(stats.histories,4);
  assert.equal(stats.alarms,2);
  for (const extra of [history(),alarms()]) {
    const next = document('branch',...branch.scene.elements,extra);
    assert.deepEqual(validateScene(next.scene),[]);
    await assert.rejects(resolveComposition(root,read({branch:next})),/主图与子图/);
  }
});

function dependency() {
  const source = {...createElement('breaker'),id:'source',statusBindings:{trip:binding('trip','state')}};
  const target = {...createElement('text'),id:'target',layer:2,text:'状态',displayRules:[rule('trip',source.id),rule()]};
  return drawing('test',source,target);
}

test('duplicates remap internal conditions, retain external sources and block removal of a used source', () => {
  const s = dependency(), before = structuredClone(s);
  assert.deepEqual(validateScene(s),[]);
  const result = duplicateElements(s,['source','target']);
  const [newSource,newTarget] = result.elements.slice(2);
  assert.equal(newTarget.displayRules[0].conditions[0].elementId,newSource.id);
  assert.equal('elementId' in newTarget.displayRules[1].conditions[0],false);
  const copy = duplicateElements(s,['target']);
  assert.equal(copy.elements.at(-1).displayRules[0].conditions[0].elementId,'source');
  assert.throws(() => deleteElements(s,['source']),/动态条件仍引用/);
  assert.deepEqual(deleteElements(s,['source','target']).elements,[]);
  assert.deepEqual(deleteElements(result,['target','source']).elements,[newSource,newTarget]);
  assert.deepEqual(s,before);
});

test('clipboard dependencies must travel together, pasted rules resolve locally and templates strip all rules', () => {
  const s = dependency();
  assert.throws(() => serializeSelection(s,['target']),/条件引用选区外/);
  const snippet = serializeSelection(s,['target','source']);
  const pasted = pasteSelection(drawing('other'),snippet,300,100);
  const [source,target] = pasted.scene.elements;
  assert.equal(source.statusBindings,undefined);
  assert.equal(target.displayRules[0].conditions[0].elementId,source.id);
  assert.notEqual(source.id,'source');
  assert.deepEqual(validateScene(pasted.scene),[]);
  const captured = captureComponent(s,['target'],'状态标签');
  assert.equal(captured.elements[0].displayRules,undefined);
  assert.deepEqual(validateComponent(captured),[]);
});

test('array copies resolve conditions to their own bay without carrying actual point assignments', () => {
  const s = dependency(), ids = ['source','target'];
  const result = arrayCopy(s,ids,{...defaultArrayOptions(s,ids),total:3,dx:260,dy:0});
  assert.deepEqual(validateScene(result.scene),[]);
  const copies = result.scene.elements.slice(2);
  assert.equal(copies.length,4);
  for (const i of [0,2]) {
    assert.equal(copies[i].statusBindings,undefined);
    assert.equal(copies[i+1].displayRules[0].conditions[0].elementId,copies[i].id);
  }
});

test('master updates preserve local display rules and cannot remove members used by those rules', () => {
  const s = dependency();
  delete s.elements[0].statusBindings;
  const template = captureComponent(s,['source','target'],'间隔');
  const base = {...template,id:'base',master:{id:'master',version:1}};
  const next = {...structuredClone(base),id:'next',master:{id:'master',version:2}};
  const instance = instantiateComponent({...drawing('test'),componentTemplates:[base,next]},base,50,50);
  const [source,target] = instance.elements;
  target.displayRules = [rule('primary',source.id)];
  const apply = () => mergeMasterInstance(instance,target.groupId,next);
  assert.deepEqual(validateScene(instance),[]);
  const updated = apply().scene;
  assert.deepEqual(updated.elements[1].displayRules,target.displayRules);
  assert.deepEqual(validateScene(updated),[]);
  next.elements = next.elements.filter(e => e.id !== source.componentRef.memberId);
  const before = structuredClone(instance);
  assert.throws(apply,/动态条件仍引用/);
  assert.deepEqual(instance,before);
});

test('panels can resize independently but do not accept rotation and style brushes', () => {
  for (const panel of [history(),alarms(),embed('child')]) {
    const capabilities = selectionCapabilities([panel]);
    assert.equal(capabilities.aspectLocked,false);
    assert.equal(capabilities.colorEditable,false);
    assert.equal(capabilities.rotationEditable,false);
    assert.throws(() => captureStyle(panel),/固定外观/);
  }
});
