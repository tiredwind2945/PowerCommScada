import test from 'node:test';
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {mkdtemp, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {basename, join} from 'node:path';
import {pathToFileURL} from 'node:url';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
const require = createRequire(import.meta.url);
const compiled = await build({entryPoints: ['ForwardingEditor', 'ForwardingUI', 'SimpleForwarding', 'ForwardPointSelection', 'Iec104ChannelSelection', 'PublishedForwardPointSelection'].map(name => new URL(`../features/forwarding/${name}.jsx`, import.meta.url).pathname), outdir: 'unused-forwarding-render', bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent', loader: {'.css': 'empty', '.svg':'dataurl'}, plugins: [{name: 'shared-react', setup(builder) { builder.onResolve({filter: /^react(?:-dom)?(?:\/.*)?$/}, args => ({path: pathToFileURL(require.resolve(args.path)).href, external: true})); }}]});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-forwarding-render-'));
let ForwardingEditor, ForwardingAddressFields, ForwardingUnknownSave, SimpleForwarding, ForwardPointSelection, Iec104ChannelSelection, PublishedForwardPointSelection;
try {
  for (const output of compiled.outputFiles.filter(file => file.path.endsWith('.js'))) await writeFile(join(temporary, basename(output.path).replace(/\.js$/, '.mjs')), output.text);
  ({ForwardingEditor, ForwardingAddressFields} = await import(pathToFileURL(join(temporary, 'ForwardingEditor.mjs')).href));
  ({ForwardingUnknownSave} = await import(pathToFileURL(join(temporary, 'ForwardingUI.mjs')).href));
  ({SimpleForwarding} = await import(pathToFileURL(join(temporary, 'SimpleForwarding.mjs')).href));
  ({ForwardPointSelection} = await import(pathToFileURL(join(temporary, 'ForwardPointSelection.mjs')).href));
  ({Iec104ChannelSelection} = await import(pathToFileURL(join(temporary, 'Iec104ChannelSelection.mjs')).href));
  ({PublishedForwardPointSelection} = await import(pathToFileURL(join(temporary, 'PublishedForwardPointSelection.mjs')).href));
} finally { await rm(temporary, {recursive: true, force: true}); }
const render = (Component, props) => renderToStaticMarkup(React.createElement(Component, props));
const simpleProps = {context: {revisionId: 'draft-1'}, page: {}, configuration: {destinations: [], iec104Ranges: []}, mappings: [], nodes: [], sourceReady: true, newProtocol: 'iec104Server', editable: true, errors: []};
test('平台和本机的批量选点默认展示自动建议，手改入口独立',()=>{
  const props={selected:{destinationId:'target-1',nodeId:'node-1'},mappings:[{destinationId:'target-1',expectedPointType:'single_point',iec104Address:{ioa:7}},{destinationId:'target-1',expectedPointType:'analog',iec104Address:{ioa:20}}],ranges:[],channels:[],client:{},page:{revisionRowVersion:'1'},editable:true};
  for(const localForward of [false,true]){
    const markup=render(Iec104ChannelSelection,{...props,localForward});
    assert.match(markup,/起始点号：8（自动建议）/);
    assert.match(markup,/>修改起始点号<\/button>/);
    assert.doesNotMatch(markup,/aria-label="遥信转发起始点号"/);
    assert.match(markup,/aria-label="起始点号"/);
  }
});
test('simple forwarding hides routine status and duplicate metadata but retains actionable notices', () => {
  const clean = render(SimpleForwarding, {...simpleProps, message: ''});
  assert.doesNotMatch(clean, /<h1>/);
  assert.match(clean, /aria-label="转发配置"/);
  assert.doesNotMatch(clean, /转发草稿|采集点已读取，可以配置转发目标。|>0 个目标<|role="status"/);
  assert.match(clean, /还没有转发目标/);
  const changed = render(SimpleForwarding, {...simpleProps, dirty: true, conflict: true, accessBlocked: true, message: '采集点读取失败，请重试。', errors: ['输出地址冲突']});
  assert.doesNotMatch(changed, /有未保存改动|填写转发目标，选择要发送的采集点。/);
  assert.match(changed, /采集点读取失败，请重试。/);
  assert.match(changed, /输出地址冲突/);
  assert.match(changed, /放弃受限的本地未保存配置/);
});
test('editor declares center engineering ownership and has no direct Forward management connection', () => {
  const markup = render(ForwardingEditor, {context: {visible: true, editable: true, projectId: 'project-1', revisionId: 'draft-1'}});
  assert.match(markup, /中心转发配置/); assert.match(markup, /保存转发草稿/); assert.match(markup, /Forward 节点执行已发布的运行子集/);
  assert.doesNotMatch(markup, /iframe|http:\/\/|API 密钥|立即连接|连接成功|直接发布节点/);
});
test('central uses the shared forwarding editor and retains the detailed configuration entry', () => {
  const markup = render(ForwardingEditor, {context: {business:'central', visible:true, editable:true, projectId:'project-1', revisionId:'draft-1'}});
  assert.match(markup, /aria-label="转发配置"/);
  assert.match(markup, /详细转发配置/);
  assert.doesNotMatch(markup, /中心转发配置/);
});
test('local point maintenance uses exactly four tabs without a separate control entry',()=>{
  const view=business=>render(ForwardingEditor,{context:{business,localForward:business==='forward',visible:true,
    editable:true,projectId:'local-project',revisionId:'local-config',actorUserId:'tester'}});
  for(const business of ['forward','central','auxiliary'])assert.doesNotMatch(view(business),/>控制路由<\/button>/);
  const props={selected:{destinationId:'target-1',nodeId:'node-1',protocol:'iec104Server',iec104Server:{commonAddress:1}},
    mappings:[],client:{},controlContext:{localForward:true,csrfToken:'token',actorUserId:'tester'},
    controlScopeEditable:true};
  const markup=render(ForwardPointSelection,props);
  const tabs=[...markup.matchAll(/role="tab"[^>]*>[\s\S]*?<\/svg>([^<]+)<\/button>/g)].map(match=>match[1]);
  assert.deepEqual(tabs,['遥信','遥测','遥控','遥调']);
  const control=render(ForwardPointSelection,{...props,forwardKind:'control'});
  assert.match(control,/role="tabpanel"/);
  assert.match(control,/aria-label="转发遥控点"/);
  assert.doesNotMatch(control,/title="控制路由"|<dialog/);
  const other=render(ForwardPointSelection,{...props,controlContext:null});
  assert.doesNotMatch(other,/>遥控<\/button>|>遥调<\/button>/);
});
test('managed forwarding tabs stage engineering mappings instead of local routes',()=>{
  const props={selected:{destinationId:'target-1',nodeId:'node-1',protocol:'iec104Server',iec104Server:{commonAddress:1}},
    mappings:[],client:{},controlScopeEditable:true};
  for(const business of ['auxiliary','central']){
    const result=render(ForwardPointSelection,{...props,forwardKind:'setpoint',controlContext:{business}});
    assert.match(result,/aria-label="工程转发遥控遥调映射"/);
    assert.match(result,/保存转发草稿/);
    assert.doesNotMatch(result,/控制路由|恢复历史|发布配置/);
  }
});
test('central compact view retains forwarding errors and publication warning', () => {
  const markup = render(SimpleForwarding, {...simpleProps, context: {business: 'central', revisionId: 'draft-1'}, message: '采集点读取失败', errors: ['输出地址冲突']});
  assert.match(markup, /sf-page--central/);
  assert.match(markup, /采集点读取失败/);
  assert.match(markup, /输出地址冲突/);
  assert.match(markup, /发布会应用完整工程配置/);
  assert.doesNotMatch(markup, /每个目标单独设置连接和转发点/);
  const forward = render(SimpleForwarding, {...simpleProps, context: {business:'forward', revisionId:'draft-1'}});
  assert.match(forward, /sf-page--central/);
  assert.doesNotMatch(forward, /每个目标单独设置连接和转发点/);
});
test('forwarding point maintenance keeps the same apply button as configuration without duplicate reminders', () => {
  for (const business of ['forward', 'auxiliary', 'central']) {
    const context = {business, revisionId:'draft-1', localForward:business==='forward'};
    const markup = render(SimpleForwarding, {...simpleProps, context, selectionView:true, dirty:true});
    assert.equal((markup.match(/>保存并生效<\/button>/g)||[]).length,1);
    assert.doesNotMatch(markup, /<button[^>]*>(保存草稿|检查与发布)<\/button>|修改尚未生效，请在转发配置中保存并生效。/);
    const configuration = render(SimpleForwarding, {...simpleProps, context, dirty:true});
    assert.match(configuration, /<button[^>]*>保存并生效<\/button>/);
  }
});
test('forward, auxiliary and central use the same workspace markup with one apply button', () => {
  const views = ['forward','auxiliary','central'].map(business => render(SimpleForwarding, {...simpleProps, dirty:true, context:{business, revisionId:'draft-1', localForward:business==='forward'}}));
  for (const markup of views) {
    assert.match(markup, /sf-page--workspace/);
    assert.equal((markup.match(/>保存并生效<\/button>/g)||[]).length, 1);
    assert.equal((markup.match(/>添加转发目标<\/button>/g)||[]).length, 1);
    assert.doesNotMatch(markup, /sf-target-toolbar|sf-page--local-forward|>保存草稿<|>检查与发布</);
  }
  const withoutPublicationNotice = markup => markup.replace(/<p class="sf-publication-note">.*?<\/p>/, '');
  assert.equal(withoutPublicationNotice(views[0]), withoutPublicationNotice(views[1]));
  assert.equal(views[1], views[2]);
});
test('unknown write exposes original lookup without generating a new write', () => {
  const markup = render(ForwardingUnknownSave, {operationId: 'operation-original', busy: false, onVerify() {}, onCopy() {}});
  assert.match(markup, /operation-original/); assert.match(markup, /查询原转发保存操作/);
  assert.doesNotMatch(markup, /重发|重新保存|新操作|type="submit"/);
});
test('same actor pending receipt survives an editor epoch reset without saving source data', () => {
  const existing = Object.getOwnPropertyDescriptor(globalThis, 'sessionStorage');
  const reference = {projectId: 'project-1', revisionId: 'draft-1', actorUserId: 'actor-1', operationId: 'operation-original'};
  const key = 'powercomm.forwarding.pending:' + JSON.stringify(['actor-1', 'project-1', 'draft-1']);
  Object.defineProperty(globalThis, 'sessionStorage', {configurable: true, value: {getItem: input => input === key ? JSON.stringify(reference) : null}});
  try {
    const markup = render(ForwardingEditor, {context: {...reference, epoch: 2, visible: true, editable: true}});
    assert.match(markup, /operation-original/); assert.match(markup, /查询原转发保存操作/); assert.doesNotMatch(markup, /password|csrfToken|localhost/);
    assert.doesNotMatch(render(ForwardingEditor, {context: {...reference, actorUserId: 'other', visible: true, editable: true}}), /operation-original|查询原转发保存操作/);
  } finally { if (existing) Object.defineProperty(globalThis, 'sessionStorage', existing); else delete globalThis.sessionStorage; }
});
test('dual point output exposes explicit IEC semantic CP56 type and no control ASDU', () => {
  const markup = render(ForwardingAddressFields, {mapping: {expectedPointType: 'double_point', iec104Address: {ioa: 100, typeId: 31}}, protocol: 'iec104Server', editable: true, onPatch() {}});
  assert.match(markup, /31 · 双点 \+ CP56/); assert.doesNotMatch(markup, /单点|遥控|45|46/);
});
test('real Modbus output displays address base, word and byte order without float32 narrowing', () => {
  const markup = render(ForwardingAddressFields, {mapping: {expectedPointType: 'analog', modbusAddress: {unitId: 1, table: 'inputRegister', offset: 4, valueEncoding: 'float64', registerCount: 4, wordOrder: 'mostSignificantFirst', byteOrder: 'bigEndian'}}, protocol: 'modbusTcpServer', editable: true, onPatch() {}});
  assert.match(markup, /从 0 开始/); assert.match(markup, /64 位浮点/); assert.match(markup, /字节序/); assert.match(markup, /字序/); assert.doesNotMatch(markup, /float32/);
});
test('central forwarding lists real targets and their selected point counts', () => {
  const destination = {destinationId:'target-1', name:'上送中心', protocol:'iec104Server', enabled:true, nodeId:'node-1', iec104Server:{listenAddress:'0.0.0.0',port:2404,commonAddress:1}};
  const configuration = {destinations:[destination], mappings:[{destinationId:'target-1',enabled:true},{destinationId:'target-1',enabled:false},{destinationId:'another',enabled:true}], iec104Ranges:[]};
  const markup = render(SimpleForwarding, {...simpleProps, context:{business:'central',revisionId:'draft-1'}, configuration, selected:destination, selectedId:'target-1', mappings:configuration.mappings.slice(0,2), nodes:['node-1']});
  assert.match(markup, /sf-target-table/);
  assert.match(markup, /0\.0\.0\.0:2404/);
  assert.match(markup, /2 点/);
  assert.match(markup, /草稿启用/);
  assert.match(markup, /待保存/);
  assert.doesNotMatch(markup, /aria-expanded="true"|sf-target-detail/);
  assert.match(markup, /转发点维护/);
  assert.match(markup, /维护点位/);
  const forward = render(SimpleForwarding, {...simpleProps, context:{business:'forward',revisionId:'draft-1'}, configuration, selected:destination, selectedId:'target-1', mappings:configuration.mappings.slice(0,2), nodes:['node-1']});
  assert.equal(forward, markup, 'forward and central render the same target table');
  const auxiliary = render(SimpleForwarding, {...simpleProps, context:{business:'auxiliary',revisionId:'draft-1'}, configuration, selected:destination, selectedId:'target-1', mappings:configuration.mappings.slice(0,2), nodes:['node-1']});
  assert.equal(auxiliary, markup, 'auxiliary uses the same target table');
});

test('forward point toolbar uses tabs for present types and keeps name or ID search', () => {
  const mappings=[{mappingId:'m1',sourcePointId:'p1',expectedPointType:'analog',iec104Address:{ioa:1}}];
  const markup=render(ForwardPointSelection,{selected:{protocol:'iec104Server',destinationId:'d1',nodeId:'n1'},mappings,client:{},page:{revisionRowVersion:'1'},visible:true,editable:true});
  assert.match(markup,/class="pc-data-type-tabs pc-tabs" role="tablist" aria-label="转发点类型"/);
  assert.match(markup,/aria-selected="true"[^>]*>.*遥测<\/button>/);
  assert.doesNotMatch(markup,/遥信<\/button>|全部类型|转发点表|aria-label="重新读取点表"/);
  assert.match(markup,/placeholder="搜索名称或点位 ID"/);assert.match(markup,/>搜索<\/button>/);assert.match(markup,/>添加点<\/button>/);
  assert.doesNotMatch(markup,/aria-label="采集通道筛选"|aria-label="转发点启用状态"|批量编号|批量启用|批量停用|移除所选|取消勾选|勾选本页/);
});


test('published forwarding has an explicit edit entry and no mutation actions in the target table',()=>{
  const selected={destinationId:'target-ro',name:'只读目标',protocol:'iec104Server',enabled:true,iec104Server:{listenAddress:'127.0.0.1',port:2404,commonAddress:1}};
  const configuration={projectId:'p1',destinations:[selected],mappings:[],iec104Ranges:[]};
  const markup=render(SimpleForwarding,{...simpleProps,configuration,selectedId:selected.destinationId,
    context:{browseForwarding:true,activeRevisionId:'release-1',onForwardingEdit(){}},onAdvanced(){}});
  assert.match(markup,/已发布 · 只读/);
  assert.match(markup,/>开始编辑<\/button>/);
  assert.match(markup,/>维护点位<\/button>/);
  assert.doesNotMatch(markup,/>添加转发目标<|>移除<|>保存并生效<|>详细转发配置</);
});

test('published forwarding points sort by output address and expose no edit actions',()=>{
  const selected={destinationId:'target-ro',protocol:'iec104Server',iec104Server:{commonAddress:1}};
  const m=(mappingId,ioa)=>({mappingId,destinationId:'target-ro',expectedPointType:'single_point',
    sourcePointId:'p-'+mappingId,enabled:true,iec104Address:{ioa,typeId:1}});
  const configuration={projectId:'project-1',mappings:[m('a',30),m('z',2)],iec104Ranges:[]};
  const markup=render(PublishedForwardPointSelection,{selected,configuration,revisionId:'release-1',kind:'signal'});
  assert.match(markup,/aria-label="已发布转发点维护"/);
  assert.match(markup,/>2 · TI 1<[\s\S]*>30 · TI 1</);
  assert.doesNotMatch(markup,/>添加点<|>删除<|>编辑<|>保存并生效</);
});
