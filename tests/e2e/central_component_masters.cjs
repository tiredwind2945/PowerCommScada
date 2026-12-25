'use strict';
const {chromium} = require('playwright');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const out = process.env.MASTER_SCREENSHOTS;

async function drawing(screenId, name, total) {
  const {createScene} = await import('../../web/features/screens/model.mjs');
  const {arrayCopy, defaultArrayOptions} = await import('../../web/features/screens/array-copy.mjs');
  const first = createScene('collector-ui', screenId, name, 'feeder');
  const ids = [first.elements.find(e => e.groupId).id];
  const {scene} = arrayCopy(first, ids, {...defaultArrayOptions(first, ids), total, reconnectBus:true});
  scene.elements.find(e => e.kind === 'text').text = name;
  for (const [i, e] of scene.elements.filter(e => e.bindingSlot).entries()) {
    const {property, unit, decimals} = e.bindingSlot;
    e.binding = {nodeId:screenId, pointId:'point-' + i, property, unit, decimals, states:[]};
  }
  const local = scene.elements.filter(e => e.kind === 'rectangle' && e.groupId)[1];
  local.fill = '#fff0cd';
  return scene;
}

(async () => {
  const browser = await chromium.launch({headless:true, executablePath:process.env.CHROME_BIN || '/usr/bin/google-chrome'});
  const page = await browser.newPage({viewport:{width:1920, height:1080}});
  const errors = [];
  page.on('pageerror', e => errors.push(e.message));
  page.setDefaultTimeout(5500);
  const dialog = page.getByRole('dialog');
  const button = name => page.getByRole('button',{name,exact:true});
  const click = name => button(name).click();
  const apply = async name => {await click(name);await dialog.waitFor({state:'hidden'});};
  async function screenshot(name) {
    if (!out) return;
    await page.mouse.move(2,2);
    await page.screenshot({path:out + '/' + name + '.png',animations:'disabled'});
  }
  try {
    const screens = new Map();
    for (const [id, name, count] of [['main','中心站 · 动力出线',12],['east','东站 · 动力出线',3],['west','西站 · 动力出线',4]]) {
      screens.set(id, {scene:await drawing(id,name,count), rowVersion:'1'});
    }
    let version = 5, batches = 0, receipt, lost = false, lookups = 0;
    const common = () => ({schemaVersion:1,projectId:'collector-ui',revisionId:'draft',revisionRowVersion:String(version)});
    // All requests, including compare-and-swap and batch writes, are in-memory only.
    await page.route('**/api/**', async route => {
      const req = route.request(), url = new URL(req.url());
      const respond = json => route.fulfill({json:{...common(), ...json}});
      if (req.method() === 'GET') {
        if (url.pathname.endsWith('/batch')) {
          assert.equal(url.searchParams.get('operationId'),receipt.operationId);
          lookups++;
          return respond(receipt);
        }
        const id = url.searchParams.get('screenId');
        if (id) return respond(screens.get(id));
        return respond({screens:[...screens.values()].map(({scene, rowVersion}) => ({screenId:scene.screenId,name:scene.name,rowVersion}))});
      }
      const input = req.postDataJSON();
      assert.equal(input.expectedRevisionRowVersion,String(version));
      const entries = input.screens || [input];
      for (const s of entries) assert.equal(s.expectedScreenRowVersion,screens.get(s.scene.screenId).rowVersion);
      for (const s of entries) {
        screens.set(s.scene.screenId,{scene:s.scene,rowVersion:String(+s.expectedScreenRowVersion+1)});
        version++;
      }
      if (!input.screens) return respond(screens.get(input.scene.screenId));
      assert.equal(url.pathname,'/api/v1/screens/batch');
      batches++;
      receipt = {operationId:input.operationId,screens:entries.map(({scene}) => ({
        screenId:scene.screenId, rowVersion:screens.get(scene.screenId).rowVersion}))};
      return lost ? route.abort('failed') : respond(receipt);
    });
    const scene = id => screens.get(id).scene;
    const save = async () => {
      await click('保存草稿');
      await page.getByRole('status').filter({hasText:'画面草稿已保存'}).waitFor();
    };
    const change = async id => {
      await page.getByLabel('选择画面',{exact:true}).selectOption(id);
      await page.locator('.sc-canvas svg.sc-scene').first().getByText(scene(id).name,{exact:true}).first().waitFor();
      await page.getByRole('tab',{name:'组件库',exact:true}).click();
    };
    const review = () => page.locator('.sc-master-toolbar').getByRole('button',{name:'版本差异'}).click();
    const adopt = async count => {
      await click('关联已有组');
      await click('全选可关联组');
      if (count === 11) await screenshot('adopt');
      await apply('关联 ' + count + ' 个组');
    };
    await page.goto((process.env.TEST_ORIGIN || 'http://127.0.0.1:5191') + '/tests/collector-editor.html?business=central');
    await change('main');
    await page.locator('.sc-canvas [data-element-kind=breaker]').first().press('Enter');
    await click('选区建母版');
    await dialog.getByLabel('母版名称').fill('10 kV 动力间隔');
    await apply('创建母版');
    await adopt(11);
    await save();
    const original = structuredClone(scene('main'));
    assert.equal(original.elements.filter(e => e.componentRef).length,120);
    for (const [id, count] of [['east',3],['west',4]]) {
      await change(id);
      await click('引入母版');
      await dialog.getByLabel('来源画面').selectOption('main');
      await dialog.getByRole('button',{name:'引入母版',exact:true}).click();
      await dialog.waitFor({state:'hidden'});
      await adopt(count);
      await save();
    }
    await change('main');
    await click('修订母版');
    await dialog.getByLabel('母版成员').selectOption('7');
    await dialog.getByLabel('填充',{exact:true}).fill('#d8ecff');
    await dialog.getByLabel('线色',{exact:true}).fill('#3176c0');
    await dialog.getByLabel('线宽',{exact:true}).fill('2');
    await screenshot('revise');
    await apply('保存为 v2');
    await click('版本记录');
    assert.equal(await button('移除本图旧版').isDisabled(),true);
    await click('取消');
    await review();
    await dialog.getByLabel('更新 102 · 动力出线').check();
    await click('全选可更新');
    assert.equal(await button('其他画面').isDisabled(),true);
    await click('比较母版');
    assert.equal(await dialog.locator('tbody tr').count(),3);
    await click('查看实例');
    await screenshot('review');
    await apply('更新 12 个实例');
    await click('撤销');
    await save();
    assert.deepEqual(scene('main').elements, original.elements);
    const sample = structuredClone(scene('main'));
    sample.projectId = 'example';
    sample.screenId = 'master-feeders';
    for (const e of sample.elements) delete e.binding;
    if (out) fs.writeFileSync(out + '/sample.json', JSON.stringify(sample, null, 2));
    await click('重做');
    await save();
    assert.equal(scene('main').elements.filter(e => e.fill === '#d8ecff').length,11);
    assert.equal(scene('main').elements.filter(e => e.fill === '#fff0cd').length,1);
    const anchors = s => s.elements.filter(e => e.kind === 'wire').map(e => [e.startAnchor,e.endAnchor]);
    assert.deepEqual(anchors(scene('main')), anchors(original));
    assert.deepEqual(scene('main').elements.map(e => e.binding),original.elements.map(e => e.binding));
    await review();
    await click('其他画面');
    await dialog.getByLabel(/东站/).check();
    await dialog.getByLabel(/西站/).check();
    await click('读取实例差异');
    await click('全选可更新');
    await dialog.getByLabel('更新 102 · 动力出线').last().uncheck();
    await screenshot('batch');
    await apply('保存 2 张草稿 · 6 个实例');
    assert.equal(batches,1);
    for (const [id,n] of [['east',3],['west',3]]) {
      const target = scene(id).componentTemplates[1];
      assert.equal(target.master.version,2);
      assert.equal(scene(id).elements.filter(e => e.componentRef?.templateId === target.id).length,n*10);
      assert.ok(scene(id).elements.filter(e => e.bindingSlot).every(e => e.binding.nodeId === id));
    }
    await page.reload();
    await change('west');
    await review();
    await click('全选可更新');
    assert.equal(await button('更新 1 个实例').isEnabled(),true);
    await click('取消');
    if (out) for (const id of screens.keys()) fs.writeFileSync(out + '/' + id + '.json', JSON.stringify(scene(id)));
    await change('main');
    await review();
    await click('其他画面');
    await dialog.getByLabel(/西站/).check();
    await click('读取实例差异');
    await click('全选可更新');
    lost = true;
    await apply('保存 1 张草稿 · 1 个实例');
    await click('核查原保存操作');
    await page.getByRole('status').filter({hasText:'原批次已确认'}).waitFor();
    assert.equal(lookups,1);
    assert.equal(batches,2);
    await page.getByLabel('导入场景',{exact:true}).setInputFiles({name:'master.json',mimeType:'application/json',buffer:Buffer.from(JSON.stringify(sample))});
    await page.getByRole('status').filter({hasText:'场景已导入编辑区'}).waitFor();
    await save();
    await page.reload();
    await change('main');
    await review();
    await click('全选可更新');
    await screenshot('example');
    await apply('更新 12 个实例');
    await save();
    assert.ok(scene('main').elements.every(e => !e.binding));
    assert.equal(scene('main').elements.filter(e => e.fill === '#d8ecff').length,11);
    assert.deepEqual(errors,[]);
    console.log('Master creation, legacy adoption, cross-screen import, local override, undo/redo, update of 6/7 remote instances and reload passed.');
  } catch (e) {
    await screenshot('failure');
    console.error(errors, (await page.locator('body').innerText()).slice(-600));
    throw e;
  } finally { await browser.close(); }
})().catch(e => {console.error(e);process.exitCode=1;});
