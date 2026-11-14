import test from 'node:test';
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {mkdtemp, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {pathToFileURL} from 'node:url';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';

const require = createRequire(import.meta.url);
const result = await build({entryPoints: [new URL('../features/diagnostics/PointDiagnostics.jsx', import.meta.url).pathname], bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent', loader: {'.css': 'empty'}, plugins: [{name: 'shared-react', setup(builder) {builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));}}]});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-diagnostics-render-'));let PointDiagnostics, DiagnosticReport;
try {const path = join(temporary, 'PointDiagnostics.mjs');await writeFile(path, result.outputFiles[0].text);({PointDiagnostics, DiagnosticReport} = await import(pathToFileURL(path).href));}
finally {await rm(temporary, {recursive: true, force: true});}
const render = (Component, props) => renderToStaticMarkup(React.createElement(Component, props));
const report = () => ({schemaVersion: 1, projectId: 'project', pointId: 'point', published: {revisionId: 'published-center', name: '进线状态', unit: '', valueKind: 'double_point', sourceStatus: 'enabled', sources: [{nodeId: 'node', channelId: 'channel', channelName: '进线采集', bindingId: 'binding', enabled: true}]}, availability: 'stale', issues: ['snapshot_revision_mismatch', 'future_issue'], runtime: {nodeId: 'node', nodeOnline: false, projectRegistered: true, expectedRevision: 'expected-connection', reportedRevision: 'reported-hello', authenticatedSessionEpoch: '9007199254740993', snapshot: {configRevision: 'snapshot-old', instanceId: 'instance', streamId: 'stream', snapshotId: 'snapshot', sessionEpoch: '9007199254740992', nextSequence: '18446744073709551615', availability: 'stale', expectedSourceGeneration: '9007199254740994', point: {pointId: 'point', bindingId: 'binding', channelId: 'channel', sourceGeneration: '9007199254740994', quality: {validity: 'bad', freshness: 'fresh', test: true, substituted: true, raw: {protocol: 'IEC104', bits: '18446744073709551615'}}, sourceTime: null, receivedTime: {seconds: '2', nanos: 987654321}}}}});

test('diagnostic entry provides manual identifiers and explains its read-only snapshot boundary', () => {
  const markup = render(PointDiagnostics, {context: {visible: true, epoch: 1}});
  assert.match(markup, /诊断点位筛选/);assert.match(markup, /选择要核对的点位/);assert.doesNotMatch(markup, /aria-label="诊断工程 ID"/);assert.match(markup, /aria-label="诊断逻辑点 ID"/);assert.doesNotMatch(markup, /查询结果不会自动刷新/);assert.match(markup, /查询 \/ 重新核对/);
  assert.match(markup, /type="submit" disabled/);assert.match(markup, /高级：按 ID 查询/);assert.match(markup, /选择诊断点位/);assert.match(markup, /筛选诊断通道/);assert.match(markup, /maxLength="128"/);assert.match(markup, /首页/);assert.match(markup, /上一页/);assert.match(markup, /下一页/);assert.doesNotMatch(markup, /<h2|重启通道|发起控制|当前设备正常/);
});
test('workspace absence returns no retained UI and preview disables queries', () => {
  assert.equal(render(PointDiagnostics, {context: {visible: false, epoch: 1}}), '');
  const markup = render(PointDiagnostics, {context: {visible: true, preview: true, epoch: 1}});
  assert.match(markup, /页面预览：查询已禁用/);assert.match(markup, /type="submit" disabled=""/);
});
test('diagnostic view distinguishes center, connection expectation, Hello claim and snapshot versions', () => {
  const markup = render(DiagnosticReport, {report: report(), queriedAt: '2026-10-13T00:00:00Z'});
  for (const label of ['已发布版本', 'published-center', '连接期望版本', 'expected-connection', '本次连接声明版本', 'reported-hello', '点快照版本', 'snapshot-old']) assert.ok(markup.includes(label));
  assert.match(markup, /不证明查询此刻节点已实际生效/);assert.match(markup, /陈旧观测/);assert.match(markup, /状态不会自动刷新/);assert.match(markup, /future_issue/);assert.match(markup, /点快照版本与中心已发布版本不一致/);
  assert.doesNotMatch(markup, /当前有效|设备在线正常|实际生效版本/);
});
test('quality, missing source timestamp and precise counters render without value or timestamp substitution', () => {
  const markup = render(DiagnosticReport, {report: report()});
  assert.match(markup, /无效 · 测试 · 替代/);assert.match(markup, /源时间<\/dt><dd><span title="缺失">缺失/);
  assert.match(markup, /1970-01-01 08:00:02\.987654321 UTC\+8/);assert.match(markup, /9007199254740993/);assert.match(markup, /18446744073709551615/);assert.match(markup, /诊断查询不读取点值/);
  assert.doesNotMatch(markup, /&quot;value&quot;|9007199254740994\.0|源时间.*当前接收时刻/);
});
test('missing source and pending snapshots do not manufacture offline or current device values', () => {
  const body = report();body.published.sources = [];body.published.sourceStatus = 'missing';body.availability = 'no_observation';body.runtime = null;body.issues = ['missing_source'];
  const markup = render(DiagnosticReport, {report: body});
  assert.match(markup, /没有来源/);assert.match(markup, /没有已发布来源/);assert.match(markup, /尚无可信点快照/);assert.match(markup, /此逻辑点尚无可核对的质量和时间观测/);
  assert.doesNotMatch(markup, /节点连接离线|本次观测已同步|&quot;value&quot;/);
});
test('unknown issue strings and metadata render as escaped text', () => {
  const body = report();body.published.name = '<img src=x onerror=alert(1)>';body.issues = ['<script>bad</script>'];
  const markup = render(DiagnosticReport, {report: body});assert.match(markup, /&lt;img/);assert.match(markup, /&lt;script&gt;bad/);assert.doesNotMatch(markup, /<img|<script>/);
});

test('device handoff keeps the stable point reference and offers a return to the same device',()=>{
 const html=render(PointDiagnostics,{context:{visible:true,epoch:1,openPoint:{projectId:'project-1',pointId:'point-1',equipmentId:'equipment-1',equipmentName:'门厅门磁',nonce:1}}});
 assert.match(html,/来自设备：门厅门磁/);assert.match(html,/point-1/);assert.match(html,/返回设备详情/);
});

test('summary keeps mismatches and quality visible while identifiers and exact timestamps start folded', () => {
  const markup = render(DiagnosticReport, {report: report(), queriedAt: '2026-11-13T23:30:00Z'});
  const visible = markup.split('<details class="pc-diag-technical"')[0];
  assert.match(visible, /诊断摘要/);assert.match(visible, /3 项与已发布版本不一致/);assert.match(visible, /无效 · 测试 · 替代/);
  assert.match(visible, /2026-11-14 07:30:00.000 UTC\+8/);assert.match(visible, /遥信 · 双点/);
  assert.ok(visible.indexOf('需要核对') < visible.indexOf('诊断摘要'));
  assert.doesNotMatch(visible, /9007199254740993|snapshot-old|published-center|reported-hello/);
  assert.match(markup, /<details class="pc-diag-technical"><summary>技术详情与完整标识/);
  assert.match(markup, /复制点位 ID/);assert.match(markup, /1970-01-01 08:00:02\.987654321 UTC\+8/);
});
test('current synchronization with bad quality retains an explicit quality warning above the details', () => {
  const body = report();body.availability = 'current';body.issues = [];body.runtime.nodeOnline = true;
  body.runtime.expectedRevision = body.runtime.reportedRevision = body.runtime.snapshot.configRevision = body.published.revisionId;
  const markup = render(DiagnosticReport, {report: body}).split('<details class="pc-diag-technical"')[0];
  assert.match(markup, /本次观测已同步/);assert.match(markup, /三项与已发布版本一致/);
  assert.match(markup, /观测质量需核对：无效 · 测试 · 替代/);assert.doesNotMatch(markup, /设备正常|可控制：是/);
});
