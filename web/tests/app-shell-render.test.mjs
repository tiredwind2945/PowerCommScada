import test from 'node:test';
import assert from 'node:assert/strict';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
import {createRequire} from 'node:module';
import {mkdtemp, writeFile, rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join, basename} from 'node:path';
import {pathToFileURL} from 'node:url';
const require = createRequire(import.meta.url);
const compiled = await build({entryPoints: [new URL('../features/reports/Reports.jsx', import.meta.url).pathname, new URL('../features/identity/LogWorkspace.jsx', import.meta.url).pathname, new URL('../app/AppShell.jsx', import.meta.url).pathname, new URL('../app/WorkspaceNavigation.jsx', import.meta.url).pathname, new URL('../features/common/AcquisitionWorkbench.jsx', import.meta.url).pathname, new URL('../features/common/AcquisitionPage.jsx', import.meta.url).pathname, new URL('../features/common/ForwardingWorkflow.jsx', import.meta.url).pathname, new URL('../features/common/ConfigurationNavigation.jsx', import.meta.url).pathname], bundle: true, write: false, outdir: 'unused-app-shell', format: 'esm', platform: 'node', loader: {'.css': 'empty', '.svg':'text'}, logLevel: 'silent',
  plugins: [{name: 'shared-react', setup(builder) {builder.onResolve({filter: /^react(?:-dom)?(?:\/.*)?$/}, args => ({path: pathToFileURL(require.resolve(args.path)).href, external: true}));}}]});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-app-shell-')); let Reports, LoginForm, PasswordForm, AcquisitionWorkbench, AcquisitionPage, ForwardingWorkflow, ConfigurationNavigation, WorkspaceNavigation, LogWorkspace;
try {
  for (const file of compiled.outputFiles) await writeFile(join(temporary, basename(file.path).replace(/\.js$/, '.mjs')), file.text);
  ({Reports} = await import(pathToFileURL(join(temporary, 'Reports.mjs')).href));
  ({LoginForm, PasswordForm} = await import(pathToFileURL(join(temporary, 'AppShell.mjs')).href));
  ({LogWorkspace} = await import(pathToFileURL(join(temporary, 'LogWorkspace.mjs')).href));
  ({WorkspaceNavigation} = await import(pathToFileURL(join(temporary, 'WorkspaceNavigation.mjs')).href));
  ({AcquisitionWorkbench} = await import(pathToFileURL(join(temporary, 'AcquisitionWorkbench.mjs')).href));
  ({ConfigurationNavigation} = await import(pathToFileURL(join(temporary, 'ConfigurationNavigation.mjs')).href));
  ({ForwardingWorkflow} = await import(pathToFileURL(join(temporary, 'ForwardingWorkflow.mjs')).href));
  ({AcquisitionPage} = await import(pathToFileURL(join(temporary, 'AcquisitionPage.mjs')).href));
} finally {await rm(temporary, {recursive: true, force: true});}
const render = (Component, props) => renderToStaticMarkup(React.createElement(Component, props));

test('workspace links cannot be followed during initial setup', () => {
  const html=render(WorkspaceNavigation,{items:[{id:'engineering',label:'工程配置',path:'/engineering'},{id:'ops',label:'运行监控',path:'/ops'}],modules:[],path:'/engineering',locked:true,onNavigate(){}});
  assert.match(html,/aria-disabled="true" tabindex="-1"/);
  assert.doesNotMatch(html,/href="\/ops"/);
  assert.match(html,/href="\/engineering"/);
});

test('one common login form keeps credentials in inputs and exposes no demo or node-address switch', () => {
  const scada = render(LoginForm, {busy: false, onSubmit() {}, businessSetting:{state:'fixed',business:'forward'}});
  assert.match(scada, /id="username"/); assert.match(scada, /id="login-button"/); assert.doesNotMatch(scada, /管理令牌|name="token"/);
});

test('password editing remains optional under the adopted login policy and keeps form selectors', () => {
  const markup = render(PasswordForm, {session: {minimumPasswordCharacters: 15, user: {passwordChangeRequired: true}}, busy: false, onSubmit() {}});
  assert.match(markup, /id="current-password"/); assert.match(markup, /id="new-password"/); assert.match(markup, /id="confirm-password"/); assert.match(markup, /id="save-password-button"/);
  assert.match(markup, /id="back-from-password"/);
});

test('common acquisition workbench renders host-specific draft stage and navigation without inventing activation', () => {
  const props = {title: '采集配置', views: [{id: 'channels', label: '通道配置'}, {id: 'points', label: '点表配置', disabled: true}], activeView: 'channels', contextSummary: '本地 Forward · 草稿 9007199254740993', editResult: {stage: 'buffered', revision: '9007199254740993', message: '已写入编辑区，尚未保存或应用。'}, children: React.createElement('input', {id: 'actual-channel-form'})};
  const buffered = render(AcquisitionWorkbench, props);
  assert.match(buffered, /aria-label="采集配置视图"/); assert.match(buffered, /aria-pressed="true"/); assert.match(buffered, /disabled=""[^>]*>点表配置/);
  assert.match(buffered, /data-configuration-stage="buffered"/); assert.match(buffered, /尚未保存或应用/); assert.match(buffered, /id="actual-channel-form"/);
  const persisted = render(AcquisitionWorkbench, {...props, contextSummary: '中心工程 · 草稿 revision-2', editResult: {stage: 'draftPersisted', revision: 'revision-2', message: '草稿已保存，尚未发布或应用。'}});
  assert.match(persisted, /data-configuration-stage="draftPersisted"/); assert.match(persisted, /尚未发布或应用/); assert.doesNotMatch(persisted, /已生效|发布成功|应用成功/);
});


 test('shared acquisition page composes actual host editors and locks scope while editing', () => {
  for (const authority of ['本地 Forward', '中心工程']) {
    const markup=render(AcquisitionPage,{ready:true,pending:true,contextSummary:authority,
      renderChannels:({renderDevicePoints})=>React.createElement('div',null,'连接参数',renderDevicePoints('channel-a',{name:'设备 A'})),
      renderPoints:({channelId,totalPoints})=>React.createElement('div',{'data-channel':channelId},totalPoints?'所有点':'实际设备点表')});
    assert.match(markup,/disabled=""[^>]*>设备点表/);assert.match(markup,/disabled=""[^>]*>工程总点表/);
    assert.match(markup,/data-channel="channel-a"/);assert.match(markup,/实际设备点表/);assert.match(markup,/连接参数/);
  }
  const empty=render(AcquisitionPage,{ready:false,renderChannels:({renderDevicePoints})=>renderDevicePoints(''),renderPoints:()=>{throw Error('unready page must not mount point editor');}});
  assert.match(empty,/选择工程并开始编辑/);
});


test('shared forwarding steps lock navigation without unmounting the host form or inventing save actions', () => {
  const markup = render(ForwardingWorkflow, {step: 1, locked: true, onStepChange() {}, children: React.createElement('input', {value: 'unsaved address', readOnly: true})});
  assert.match(markup, /aria-current="step" disabled="">2. 源点与输出地址/);
  assert.match(markup, /disabled="">下一步：发送策略/);
  assert.match(markup, /unsaved address/);
  assert.doesNotMatch(markup, /type="submit"|已生效|保存成功/);
});


test('configuration navigation keeps the editing section available and disables leaving it', () => {
  const markup = render(ConfigurationNavigation, {items: [{id:'acquisition'}, {id:'forwarding'}, {id:'publication'}], current:'forwarding', pending:true, onSelect() {}});
  assert.match(markup, /aria-current="page" aria-controls="local-configuration-forwarding">转发配置/);
  assert.match(markup, /aria-controls="local-configuration-acquisition" disabled="">采集配置/);
  assert.match(markup, /aria-controls="local-configuration-publication" disabled="">保存与应用/);
});

test('fixed deployment business is shown read-only on login without offering other business choices', () => {
 const html=render(LoginForm,{busy:false,onSubmit(){},businessSetting:{state:'fixed',business:'auxiliary'}});
 const editable=render(LoginForm,{busy:false,onSubmit(){},businessSetting:{state:'fixed',business:'auxiliary',reselectable:true,version:'1'}});
 assert.doesNotMatch(editable,/重新选择|name="business"/);assert.doesNotMatch(html,/重新选择/);
 assert.match(html,/当前业务/);assert.match(html,/辅控系统/);assert.doesNotMatch(html,/name="business"/);
 const unset=render(LoginForm,{busy:false,onSubmit(){},businessSetting:{state:'unconfigured',business:null}});
 assert.doesNotMatch(unset,/首次登录选择业务后固定/);assert.doesNotMatch(unset,/name="business"|id="login-button"/);assert.match(unset,/执行安装器/);
});


test('business navigation identifies the active business without revealing ungranted modules', () => {
  const items=[{id:'acquisition',label:'采集配置',path:'/acquisition',module:'acquisition'}, {id:'forwarding',label:'转发配置',path:'/forwarding',module:'forwarding'}];
  for (const [business,label] of [['forward','采集转发'],['auxiliary','辅控系统'],['central','集控系统']]) {
    const html=render(WorkspaceNavigation,{items,modules:['acquisition'],path:'/acquisition',business,onNavigate(){}});
    assert.match(html,new RegExp(label)); assert.match(html,/采集配置/); assert.doesNotMatch(html,/转发配置/); assert.match(html,/aria-current="page"/);
  }
});

test('system information remains reachable before publishing while navigation guards still own edits', () => {
  const html=render(WorkspaceNavigation,{items:[{id:'systemInfo',label:'系统信息',path:'/system-info',group:'maintenance'},{id:'centralDiagnostics',label:'日志与事件',path:'/diagnostics',group:'maintenance'}],modules:[],path:'/engineering',business:'forward',locked:true,onNavigate(){}});
  assert.match(html,/href="\/system-info"/);assert.doesNotMatch(html,/href="\/diagnostics"/);
});

 test('reports render for auxiliary and central only and do not mount hidden pages', () => {
  for (const business of ['auxiliary','central']) {
    const html=render(Reports,{context:{business,visible:true,projectId:'project-test'}});
    assert.match(html,/aria-label="运行报表"/);
    assert.match(html,/生成报表/);
    assert.doesNotMatch(html,/集控运行报表/);
    assert.equal(render(Reports,{context:{business,visible:false}}),'');
  }
  for (const business of ['forward',null,'unexpected'])
    assert.equal(render(Reports,{context:{business,visible:true}}),'');
});

test('forward and auxiliary use the same scrollable navigation and clock without changing central',()=>{
  const props={id:'workspace-navigation',items:[{id:'systemInfo',label:'系统信息',path:'/system-info',group:'maintenance'}],modules:[],path:'/engineering',onNavigate(){}};
  for(const business of ['forward','auxiliary']){
    const html=render(WorkspaceNavigation,{...props,business});
    assert.match(html,/pc-app-navigation--shared/);assert.match(html,/pc-navigation-scroll/);
    assert.equal((html.match(/aria-label="当前时间与时区"/g)||[]).length,1);
  }
  const central=render(WorkspaceNavigation,{...props,business:'central'});
  assert.doesNotMatch(central,/pc-app-navigation--shared|pc-navigation-clock|pc-navigation-scroll/);
});

test('common logs retain source notice and details without a second records table',()=>{
  const props={toolbar:React.createElement('button',null,'刷新'),records:[{id:'1',time:'2026-11-26 11:00:00',level:'信息',source:'采集',content:'连接已建立',details:React.createElement('details',null,React.createElement('summary',null,'查看详情'),'原记录')}],loaded:true};
  for(const notice of ['本次进程内存记录，重启后清空','持久审计记录']){
    const markup=render(LogWorkspace,{...props,notice});
    assert.equal((markup.match(/<table>/g)||[]).length,1);assert.match(markup,/时间（北京）/);assert.match(markup,/来源 \/ 动作/);
    assert.match(markup,/连接已建立/);assert.match(markup,/原记录/);assert.match(markup,new RegExp(notice));
  }
});
