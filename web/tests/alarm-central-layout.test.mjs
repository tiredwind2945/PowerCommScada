import test from 'node:test';
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {fileURLToPath} from 'node:url';

const require=createRequire(import.meta.url);
const {build}=require('esbuild');
const React=require('react');
const {renderToStaticMarkup}=require('react-dom/server');
const web=fileURLToPath(new URL('../',import.meta.url));
const bundle=await build({stdin:{contents:"export {AlarmRuntime} from './features/alarms/AlarmRuntime.jsx'",resolveDir:web,loader:'jsx'},bundle:true,write:false,platform:'node',format:'cjs',external:['react'],loader:{'.css':'empty'}});
const module={exports:{}};
new Function('module','exports','require',bundle.outputFiles[0].text)(module,module.exports,require);
const render=(business,projectId='project')=>renderToStaticMarkup(React.createElement(module.exports.AlarmRuntime,{context:{projectId,visible:true,business}}));

test('集控告警保留真实工具并默认收起低频入口',()=>{
  const html=render('central');
  for(const label of ['批量确认与检修','保留告警历史','隔离历史重建','恢复边界','观测恢复核对'])assert.match(html,new RegExp(`<summary>${label}</summary>`));
  assert.match(html,/<h3>当前告警<\/h3>/);
  assert.doesNotMatch(html,/切换工程|aria-label="选择工程"/);
  assert.match(html,/id="alarm-current-state-rows"/);
  assert.match(html,/id="alarm-history-root"/);
  assert.match(html,/id="alarm-recovery-root"/);
  assert.match(html,/id="alarm-anchor-root"/);
});
test('集控等待内部工程上下文，不展示工程选择或未读取的告警表',()=>{
  const html=render('central','');
  assert.doesNotMatch(html,/选择工程后查看告警/);
  assert.doesNotMatch(html,/<summary>选择工程<\/summary>|工程 ID|查询告警/);
  assert.match(html,/正在核验工程状态并读取告警/);
  assert.match(html,/<button type="button" disabled="">刷新状态<\/button>/);
  assert.doesNotMatch(html,/当前筛选范围内没有告警状态/);
  assert.doesNotMatch(html,/id="alarm-current-state-rows"/);
});

test('其他业务不套用集控折叠结构',()=>{
  const html=render('auxiliary');
  assert.doesNotMatch(html,/<summary>批量确认与检修<\/summary>/);
  assert.doesNotMatch(html,/<summary>隔离历史重建<\/summary>/);
  assert.match(html,/id="alarm-history-root"/);
  assert.match(html,/id="alarm-anchor-root"/);
});
