'use strict';
const assert = require('node:assert/strict');
const {chromium} = require('playwright');
const draftApi = require('./central_editor_fixture.cjs');

const points = Array.from({length: 36}, (_, i) => ({
  pointId: 'p' + String(i + 1).padStart(2, '0'), nodes: ['node'],
  name: (101 + Math.floor(i / 3)) + [' 开关位置', ' 电流', ' 有功功率'][i % 3],
  type: i % 3 === 0 ? 'single_point' : 'analog', unit: ['', 'A', 'kW'][i % 3]
}));

(async () => {
  const browser = await chromium.launch({headless: true, executablePath: process.env.CHROME_BIN || '/opt/google/chrome/chrome'});
  const page = await browser.newPage({viewport: {width: 1920, height: 1080}});
  const screenshot = async name => {
    if (!process.env.BATCH_SCREENSHOTS) return;
    await page.mouse.move(1, 1);
    await page.screenshot({path: process.env.BATCH_SCREENSHOTS + '/' + name + '.png', animations:'disabled'});
  };
  const errors = [];
  page.on('pageerror', error => errors.push(error.message));
  try {
    const draft = await draftApi(page, points);
    page.setDefaultTimeout(6500);
    const button = name => page.getByRole('button', {name, exact: true});
    const click = name => button(name).click();
    const layers = () => page.getByRole('tab', {name: '图层', exact: true}).click();
    const canvas = page.locator('.sc-canvas svg.sc-scene').first();
    const kind = name => canvas.locator('[data-element-kind="' + name + '"]');
    const save = async () => {
      await click('保存草稿');
      await page.getByRole('status').filter({hasText: '画面草稿已保存'}).waitFor();
      return draft.saved.scene;
    };
    await page.goto((process.env.TEST_ORIGIN || 'http://127.0.0.1:5190') + '/tests/collector-editor.html?business=central');
    await click('选择模板');
    const dialog = page.getByRole('dialog');
    await dialog.getByText('标准出线间隔', {exact: true}).click();
    await dialog.getByRole('button', {name: '创建', exact: true}).click();
    await click('间隔复制');
    await click('设为 12 回');
    const start = dialog.locator('[data-array-field=start]');
    await start.fill('101');
    assert.equal(await button('应用复制').isDisabled(), true);
    await start.fill('102');
    await dialog.locator('[data-array-field=reconnectBus]').check();
    await screenshot('array');
    await click('应用复制');
    await dialog.waitFor({state:'hidden'});
    assert.equal(await kind('breaker').count(), 12);
    assert.equal(await canvas.locator('.sc-element-selected').count(), 120);
    await click('跨间隔批量改绑');
    await dialog.getByText('12 个间隔 · 36 个槽').waitFor();
    await dialog.getByRole('button', {name:'取消', exact:true}).click();
    await click('撤销');
    assert.equal(await kind('breaker').count(), 1);
    await click('重做');
    assert.equal(await kind('breaker').count(), 12);

    await layers();
    await click('切换图层 出线间隔');
    await click('只看当前层');
    assert.equal(await kind('busbar').count(), 0);
    await click('退出独显');
    assert.equal(await kind('busbar').count(), 1);
    await click('选中本层');
    await click('跨间隔批量改绑');
    await click('读取目录');
    await dialog.getByText(/按当前目录的 36 个点核对/).waitFor();
    const source = dialog.getByLabel('间隔点位映射');
    const lines = points.map((p,i) => p.nodes[0] + ',' + p.pointId + (i % 3 ? '' : i % 6 ? ',1,0' : ',0,1'));
    await source.fill(lines.slice(0, -1).join('\n'));
    assert.equal(await button('应用全部改绑').isDisabled(), true);
    await source.fill(lines.join('\n'));
    assert.equal(await button('应用全部改绑').isEnabled(), true);
    await dialog.getByText('分位 1 · 合位 0').first().waitFor({state:'attached'});
    await screenshot('bindings');
    await click('应用全部改绑');
    await dialog.waitFor({state:'hidden'});
    await click('撤销');
    const unbound = await save();
    assert.ok(unbound.elements.every(e => !e.binding));
    if (process.env.BATCH_SCREENSHOTS)
      require('node:fs').writeFileSync(process.env.BATCH_SCREENSHOTS + '/unbound.json', JSON.stringify(unbound, null, 2));
    await click('重做');
    const scene = await save();
    if (process.env.BATCH_SCREENSHOTS)
      require('node:fs').writeFileSync(process.env.BATCH_SCREENSHOTS + '/mapped.json', JSON.stringify(scene));
    const slots = scene.elements.filter(e => e.bindingSlot);
    assert.deepEqual(slots.map(e => e.binding.pointId), points.map(p => p.pointId));
    assert.ok(slots.every(e => e.binding.nodeId === 'node' && e.drawingLayerId === 'feeders'));
    const bus = scene.elements.find(e => e.kind === 'busbar');
    const taps = scene.elements.filter(e => e.startAnchor?.elementId === bus.id);
    assert.equal(new Set(taps.map(e => e.startAnchor.busRatio)).size, 12);
    assert.equal(new Set(taps.map(e => e.groupId)).size, 12);
    assert.deepEqual(slots.filter(e => e.kind === 'breaker').map(e => e.bindingSlot.label),
      Array.from({length:12}, (_,i) => (101 + i) + ' 开关位置'));
    assert.deepEqual(slots.filter(e => e.kind === 'breaker').map(e => e.binding.states.find(s => s.meaning === 'open').value),
      Array.from({length:12}, (_,i) => String(i % 2)));

    await click('锁定图层 出线间隔');
    assert.equal(await kind('breaker').first().getAttribute('role'), null);
    const drag = async (x, y, dx, dy) => {
      const [a,b] = await canvas.evaluate((svg, {x, y, dx, dy}) => [[x,y],[x+dx,y+dy]].map(([px,py]) => {
        const p = new DOMPoint(px, py).matrixTransform(svg.getScreenCTM());
        return [p.x, p.y];
      }), {x,y,dx,dy});
      await page.mouse.move(...a);
      await page.mouse.down();
      await page.mouse.move(...b, {steps:6});
    };
    await click('适应画布');
    await drag(600,180,0,40);
    await page.mouse.up();
    await page.getByRole('alert').filter({hasText:'受保护的连线'}).waitFor();
    await click('隐藏图层 出线间隔');
    assert.equal(await kind('breaker').count(), 0);
    await click('只读预览');
    assert.equal(await kind('breaker').count(), 12);
    await click('返回编辑');
    assert.equal(await kind('breaker').count(), 0);
    const hidden = await save();
    assert.ok(hidden.drawingLayers[1].hidden && hidden.drawingLayers[1].locked);
    assert.deepEqual(hidden.elements, scene.elements);
    await page.reload();
    await page.getByLabel('选择画面', {exact:true}).selectOption(scene.screenId);
    await layers();
    await click('显示图层 出线间隔');
    assert.equal(await kind('breaker').first().getAttribute('role'), null);
    await click('解锁图层 出线间隔');
    assert.equal(await kind('breaker').first().getAttribute('role'), 'button');
    await click('适应画布');
    await screenshot('feeders');
    await page.getByLabel('智能对齐').check();
    await drag(120,50,3,16);
    // A vertical SVG line has a zero-width bounding box. Check the matched edge directly.
    await canvas.locator('[data-alignment-guide][x1="48"][x2="48"]').waitFor({state:'attached'});
    await page.mouse.up();
    await click('撤销');
    await kind('text').first().click();
    await click('格式刷');
    await kind('text').nth(1).click();
    await page.keyboard.press('Escape');
    await click('新建图层');
    await page.getByLabel('图层名称').fill('母线标注');
    await click('创建图层');
    await kind('text').nth(1).click();
    await click('移入当前层');
    await click('查找替换');
    await dialog.getByLabel('查找文字').fill('动力出线');
    await dialog.getByLabel('替换为').fill('馈线');
    await dialog.getByLabel('查找范围').selectOption('scene');
    await click('替换选中（12）');
    await dialog.waitFor({state:'hidden'});
    const edited = await save();
    const [title, caption] = edited.elements.filter(e => e.kind === 'text');
    assert.equal(caption.stroke, title.stroke);
    assert.equal(caption.text, 'Ⅰ段母线');
    assert.equal(caption.drawingLayerId, edited.drawingLayers[2].id);
    assert.equal(edited.elements.filter(e => e.text?.endsWith(' · 馈线')).length, 12);
    assert.equal(edited.elements.filter(e => e.binding).length, 36);
    await page.getByLabel('导入场景', {exact:true}).setInputFiles({name:'feeders.json', mimeType:'application/json',
      buffer:Buffer.from(JSON.stringify({...unbound, projectId:'example', screenId:'sample-feeders'}))});
    await page.getByRole('status').filter({hasText:'场景已导入编辑区'}).waitFor();
    assert.deepEqual(await save(), unbound);
    assert.deepEqual(errors, []);
    console.log('Central batch editor: 12 feeders, 36 slots, undo/redo, layer protection, preview, reload, brush and replace passed.');
  } catch (error) {
    await screenshot('failure');
    if (errors.length) console.error(errors);
    throw error;
  } finally {
    await browser.close();
  }
})().catch(error => {console.error(error);process.exitCode = 1;});
