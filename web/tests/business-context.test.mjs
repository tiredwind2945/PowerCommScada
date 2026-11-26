import test from 'node:test';
import assert from 'node:assert/strict';
import {businessModules, businessAvailable, businessForLogin, requiresBusinessSelection, quickSetupWorkspace} from '../app/business-context.mjs';
import {resolveRoute} from '../app/router.mjs';
import {pagePointRecords, writePointDraft, beginPointDraft} from '../forward/src/features/management/pointDraft.mjs';

const registry = {hostKind:'scada',authKind:'sessionCookie'};
const session = {user:{userId:'operator'}};
const modules = ['configuration','acquisition','points','forwarding','monitoring','screens','equipment','alarms','history','control','identity'];
const workspace = id => ({id,name:id,entryPath:`/${id}`});
test('login uses the latest service business even when the open form has an older choice', () => {
  assert.equal(businessForLogin({state:'fixed',business:'forward'}, 'auxiliary'), 'forward');
  assert.equal(businessForLogin({state:'unconfigured',business:null}, 'auxiliary'), 'auxiliary');
  assert.equal(businessForLogin({state:'unconfigured',business:null}, 'unexpected'), null);
});
test('business routing never creates capabilities or accepts unselected deep links', () => {
  for (const business of ['forward','auxiliary','central']) {
    for (const count of [0,1,3]) {
      const context = {modules,workspaces:['ops','engineering','diagnostics'].slice(0,count).map(workspace)};
      const route = resolveRoute({registry,session,context,path:'/engineering',selectedWorkspaceId:null});
      assert.equal(route.page,count === 1 ? 'workspace' : 'workspaces');
      assert.equal(requiresBusinessSelection(registry,session,context,route,business),false);
      assert.equal(requiresBusinessSelection(registry,session,context,route,null),count > 0);
      assert.ok(businessModules(context.modules,business).every(id => context.modules.includes(id)));
    }
  }
  const context={modules:['screens'],workspaces:[workspace('ops')]};
  assert.equal(businessAvailable(context,'forward'),false);
  assert.equal(businessAvailable(context,'unknown'),false);
  assert.equal(requiresBusinessSelection(registry,session,context,{page:'password'},null),false);
  assert.equal(requiresBusinessSelection({hostKind:'forwardLocal'},session,context,{page:'workspace'},null),false);
});
test('quick setup defaults only for supported businesses with both workspace and module', () => {
  const context={modules,workspaces:[workspace('ops'),workspace('engineering'),workspace('diagnostics')]};
  for(const business of ['forward','auxiliary','central']) {
    const selected=quickSetupWorkspace(registry,context,business);
    assert.equal(selected.id,'engineering');
    assert.equal(resolveRoute({registry,session,context,path:selected.entryPath,selectedWorkspaceId:selected.id}).workspace,'engineering');
  }
  assert.equal(quickSetupWorkspace(registry,{...context,modules:['monitoring']},'forward'),null);
  assert.equal(quickSetupWorkspace(registry,{...context,modules:['monitoring']},'central'),null);
  assert.equal(quickSetupWorkspace(registry,{...context,workspaces:[workspace('ops')]},'auxiliary'),null);
  assert.equal(quickSetupWorkspace(registry,{...context,workspaces:[workspace('ops')]},'central'),null);
  assert.equal(quickSetupWorkspace({hostKind:'forwardLocal'},context,'forward'),null);
});
test('SCADA collection presentation excludes screens, controls and auxiliary modules without mutating grants', () => {
  const original=[...modules];
  const selected=businessModules(modules,'forward');
  assert.deepEqual(modules,original);
  for(const module of ['screens','equipment','alarms','history','control']) assert.ok(!selected.includes(module));
  assert.deepEqual(businessModules(modules,'auxiliary'),original.filter(id=>id!=='screens'));
  assert.equal(businessAvailable({modules:['screens'],workspaces:[workspace('ops')]},'auxiliary'),false);
  assert.deepEqual(businessModules(modules,'central'),original);
});
test('Forward device point scope includes disabled bindings and output references; writes preserve the full project', () => {
  const project={schemaVersion:6,channels:[{id:'a'},{id:'b'}],points:[{id:'input',name:'温度',kind:1,valueType:2},{id:'output',name:'输出',kind:0,valueType:0},{id:'other',name:'其他',kind:1,valueType:2},{id:'derived',name:'派生',kind:1,valueType:2}],bindings:[{id:'ba',channelId:'a',pointId:'input',mode:0,enabled:false},{id:'bo',channelId:'a',pointId:'output',mode:1},{id:'bb',channelId:'b',pointId:'other',mode:0}],extension:{keep:true}};
  assert.deepEqual(pagePointRecords(project,'',0,25,'a').rows.map(p=>p.id),['input','output']);
  assert.equal(pagePointRecords(project,'温度',0,25,'a').total,1);
  assert.equal(pagePointRecords(project,'',0,25,'missing').total,0);
  assert.equal(pagePointRecords(project,'',0,25).total,4);
  const text=JSON.stringify(project),draft=beginPointDraft({text,revision:'7',mode:'edit',id:'input'});
  draft.record.name='温度修订';
  const result=JSON.parse(writePointDraft({text,revision:'7',draft}));
  assert.equal(result.points.length,4);assert.deepEqual(result.bindings,project.bindings);assert.deepEqual(result.extension,project.extension);
});
