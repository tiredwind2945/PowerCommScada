// Isolated component browser test. All HTTP responses are controlled fixtures.
const assert = require('node:assert/strict');
const path = require('node:path');
const {build} = require(require.resolve('esbuild', {paths: [path.resolve(__dirname, '../../web')]}));
const {chromium} = require('playwright');

(async () => {
  const root = path.resolve(__dirname, '../..');
  const source = `import React from 'react';
import {createRoot} from 'react-dom/client';
import {ScadaAcquisition} from './workspaces/engineering/ScadaAcquisition.jsx';
const point={projectId:'project',revisionId:'draft',business:'central',csrfToken:'csrf',epoch:1,editable:true,onChanged(){},onSessionExpired(){}};
const context={point,channel:{revisionId:'draft'},historyVisible:true};
createRoot(document.getElementById('root')).render(<ScadaAcquisition context={context}/>);`;
  const bundled = await build({stdin: {contents: source, resolveDir: path.join(root, 'web'), sourcefile: 'history-fixture.jsx', loader: 'jsx'},
    bundle: true, platform: 'browser', format: 'iife', write: false, logLevel: 'silent',
    loader: {'.css': 'empty', '.svg': 'dataurl', '.png': 'dataurl'}, define: {'process.env.NODE_ENV': '"production"'}});
  let revision = 1, failId = '', writes = [];
  const policy = {schemaVersion: 1, onValueChange: true, onQualityChange: true, periodicMillis: null, maximumGapMillis: null, floatDeadband: 0, inputSource: 'realtime'};
  const row = (id, name, type, historyPolicy) => ({pointId: id, name, type, unit: type === 'analog' ? 'V' : '',
    rowVersion: '1', iec104Inputs: [{bindingId: `binding-${id}`, channelId: 'channel', ioa: 1,
      typeId: type === 'analog' ? 13 : 1, enabled: true}], historyPolicy});
  const rows = [row('p-a', '电压', 'analog', null), row('p-b', '遥信', 'single_point', null), row('p-c', '已有策略', 'single_point', policy)];
  const browser = await chromium.launch({headless: true, executablePath: process.env.CHROME_PATH || '/usr/bin/google-chrome', args: ['--no-sandbox']});
  try {
    const page = await browser.newPage();
    const errors = []; page.on('pageerror', error => errors.push(error.message));
    await page.route('http://history-fixture.test/**', async route => {
      const request = route.request(), url = new URL(request.url());
      if (url.pathname === '/app.js') return route.fulfill({contentType: 'text/javascript', body: bundled.outputFiles[0].text});
      if (url.pathname === '/') return route.fulfill({contentType: 'text/html', body: '<div id="root"></div><script src="/app.js"></script>'});
      if (url.pathname === '/api/v1/draft-points/list') {
        const term = (url.searchParams.get('text') || '').toLowerCase();
        const visible = rows.filter(point => !term || point.pointId.toLowerCase().includes(term) || point.name.toLowerCase().includes(term));
        const pageSize=Number(url.searchParams.get('limit')||50);
        const numbered=url.searchParams.has('page');
        return route.fulfill({json: {schemaVersion: '1', projectId: 'project', revisionId: 'draft', revisionRowVersion: String(revision), points: visible, nextAfterPointId: null,
          ...(numbered?{pageNumber:1,pageSize,totalCount:visible.length,totalPages:1,afterPointId:null}:{})}});
      }
      if (url.pathname === '/api/v1/draft-points' && request.method() === 'PUT') {
        const body = request.postDataJSON(); assert.equal(body.expectedRevisionRowVersion, String(revision));
        const target = rows.find(point => point.pointId === body.pointId); assert.ok(target);
        writes.push(body.pointId); target.historyPolicy = body.historyPolicy;if(Object.hasOwn(body,'stateSemantics'))target.stateSemantics=body.stateSemantics; target.rowVersion = String(Number(target.rowVersion) + 1); revision++;
        if (body.pointId === failId) return route.fulfill({status: 503, json: {message: '结果未知'}});
        return route.fulfill({json: {...target, schemaVersion: '1', projectId: 'project', revisionId: 'draft'}});
      }
      return route.fulfill({status: 404, json: {message: 'unknown fixture request'}});
    });
    await page.goto('http://history-fixture.test/');
    await page.getByRole('button',{name:'点位状态配置'}).click();
    await page.getByRole('button', {name: '电压', exact: true}).waitFor();
    await page.getByLabel('选择点位 遥信',{exact:true}).check();
    await page.getByLabel('选择点位 已有策略',{exact:true}).check();
    await page.getByRole('button',{name:/批量设置开关状态/}).click();
    assert.equal(await page.getByRole('button',{name:'保存选中点位状态'}).isDisabled(),true);
    await page.getByLabel('单点状态含义').selectOption('zero-closed');
    await page.getByRole('button',{name:'保存选中点位状态'}).click();
    await page.getByLabel('批量设置开关状态').waitFor({state:'detached'});
    assert.deepEqual(writes,['p-b','p-c']);
    assert.equal(rows[1].stateSemantics.falseText,'合');assert.equal(rows[1].stateSemantics.trueText,'分');
    assert.equal(rows[2].stateSemantics.origin,'manual');writes=[];
    await page.getByRole('button',{name:'重新读取点表'}).click();
    await page.getByRole('button',{name:'电压',exact:true}).waitFor();
    await page.getByLabel('搜索完整点表').fill('遥信');
    await page.getByRole('button', {name: '搜索', exact: true}).click();
    await page.waitForFunction(() => document.querySelectorAll('tbody tr').length === 1);
    assert.equal(await page.locator('tbody tr').first().innerText().then(text => text.includes('遥信')), true);
    await page.getByLabel('搜索完整点表').fill('');
    await page.getByLabel('搜索完整点表').press('Enter');
    await page.waitForFunction(() => document.querySelectorAll('tbody tr').length === 3);
    await page.getByLabel('选择本页筛选点位').check();
    await page.getByRole('button', {name: /批量设置历史/}).click();
    await page.getByText(/最多选择 50000 个留史点/).waitFor();
    await page.getByRole('button', {name: '保存选中点位历史'}).click();
    await page.getByLabel('批量设置历史').waitFor({state: 'detached'});
    assert.deepEqual(writes, ['p-a', 'p-b']);
    assert.equal(rows[0].historyPolicy.periodicMillis, 60000);
    assert.equal(rows[1].historyPolicy.onValueChange, true);
    assert.deepEqual(rows[2].historyPolicy, policy);
    await page.getByRole('button', {name: '重新读取点表'}).click();
    await page.getByRole('button', {name: '电压', exact: true}).waitFor();
    await page.getByLabel('选择本页筛选点位').check();
    await page.getByRole('button', {name: /批量设置历史/}).click();
    await page.getByLabel('批量历史记录状态').selectOption('disabled');
    failId = 'p-b';
    await page.getByRole('button', {name: '保存选中点位历史'}).click();
    await page.getByText(/已确认保存 1\/3 个点位；批量设置已停止/).waitFor();
    assert.deepEqual(writes, ['p-a', 'p-b', 'p-a', 'p-b']);
    assert.equal(rows[2].historyPolicy.onValueChange, true);
    await page.getByLabel('批量设置历史').getByRole('button',{name:'取消'}).click();
    const double=row('p-d','双点','double_point',null);double.iec104Inputs[0].typeId=3;
    const enumerated=row('p-e','枚举','enumeration',null);enumerated.iec104Inputs=[];
    rows.push(double,enumerated);failId='';writes=[];
    await page.getByRole('button',{name:'重新读取点表'}).click();
    await page.getByLabel('选择点位 双点').check();
    await page.getByRole('button',{name:/批量设置开关状态/}).click();
    await page.getByLabel('双点状态含义').selectOption('zero-closed');
    await page.getByRole('button',{name:'保存选中点位状态'}).click();
    await page.getByLabel('批量设置开关状态').waitFor({state:'detached'});
    assert.deepEqual(double.stateSemantics,{schemaVersion:2,openValue:'on',closedValue:'off',origin:'manual'});
    await page.getByRole('button',{name:'重新读取点表'}).click();
    await page.getByLabel('选择点位 枚举').check();
    await page.getByRole('button',{name:/批量设置开关状态/}).click();
    await page.getByLabel('批量分位源值').fill('A');await page.getByLabel('批量合位源值').fill('B');
    await page.getByRole('button',{name:'保存选中点位状态'}).click();
    await page.getByLabel('批量设置开关状态').waitFor({state:'detached'});
    assert.deepEqual(enumerated.stateSemantics,{schemaVersion:2,openValue:'A',closedValue:'B',origin:'manual'});
    assert.deepEqual(errors, []);
    console.log('PASS: central page bulk switch semantics and history, revision chaining, unknown outcome stops; fixture HTTP only');
  } finally { await browser.close(); }
})().catch(error => {console.error(error); process.exitCode = 1;});
