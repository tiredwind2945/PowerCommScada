'use strict';
// Exercise the desktop editor and its real SVG interactions with an in-memory draft API.
const assert = require('node:assert/strict');
const {chromium} = require('playwright');

function assertPoint([x, y], [expectedX, expectedY], label) {
  assert.ok(Math.abs(x - expectedX) <= 1e-5 && Math.abs(y - expectedY) <= 1e-5,
    `${label}: (${x}, ${y}) expected (${expectedX}, ${expectedY})`);
}

function checkDraft(scene, id) {
  const first = kind => scene.elements.find(item => item.kind === kind);
  const bus = first('busbar'), isolator = first('disconnector'), breaker = first('breaker'), load = first('motor');
  assert.equal(breaker.id, id);
  const x = breaker.x + breaker.width / 2, y = breaker.y + breaker.height / 2;
  function connection(from, to, start, end) {
    const links = scene.elements.filter(item => item.kind === 'wire'
      && item.startAnchor?.elementId === from.elementId && item.endAnchor?.elementId === to.elementId);
    assert.equal(links.length, 1, `expected one wire from ${from.elementId} to ${to.elementId}`);
    const [wire] = links;
    assert.deepEqual(wire.startAnchor, from);
    assert.deepEqual(wire.endAnchor, to);
    assert.equal(wire.rotation, 0);
    const world = p => [wire.x + p.x, wire.y + p.y];
    assertPoint(world(wire.points[0]), start, 'wire start');
    assertPoint(world(wire.points.at(-1)), end, 'wire end');
    return wire.id;
  }
  connection({elementId: bus.id, busRatio: (300 - bus.x) / bus.width},
    {elementId: isolator.id, terminal: 1}, [300, 256], [300, 310]);
  const upper = connection({elementId: isolator.id, terminal: 2},
    {elementId: id, terminal: 1}, [300, 362], [x, y - 30]);
  const lower = connection({elementId: id, terminal: 2},
    {elementId: load.id, terminal: 1}, [x, y + 30], [300, 484]);
  return {x, y, upper, lower};
}

(async () => {
  const browser = await chromium.launch({headless: true, executablePath: process.env.CHROME_BIN || '/opt/google/chrome/chrome'});
  try {
    const page = await browser.newPage({viewport: {width: 1920, height: 1080}});
    const errors = [];
    page.on('pageerror', error => errors.push(error.message));
    const draft = await require('./central_editor_fixture.cjs')(page);
    const click = name => page.getByRole('button', {name, exact: true}).click();
    await page.goto((process.env.TEST_ORIGIN || 'http://127.0.0.1:5190') + '/tests/collector-editor.html?business=central');
    await click('选择模板');
    const dialog = page.getByRole('dialog');
    await dialog.getByText('电气主接线图', {exact: true}).click();
    await dialog.getByRole('button', {name: '创建', exact: true}).click();
    const canvas = page.locator('svg.sc-scene[role="group"]');
    const breaker = canvas.locator('[data-element-kind="breaker"]').first();
    const id = await breaker.getAttribute('data-element-id');

    async function dragAndSave(x, y, dx) {
      await click('适应画布');
      await breaker.scrollIntoViewIfNeeded();
      const [start, end] = await canvas.evaluate((svg, {x, y, dx}) => [x, x + dx].map(px => {
        const point = new DOMPoint(px, y).matrixTransform(svg.getScreenCTM());
        return {x: point.x, y: point.y};
      }), {x, y, dx});
      await page.mouse.move(start.x, start.y);
      await page.mouse.down();
      await page.mouse.move(end.x, end.y, {steps: 10});
      await page.mouse.up();
      await click('保存草稿');
      await page.getByRole('status').filter({hasText: '画面草稿已保存'}).waitFor();
      const result = checkDraft(draft.saved.scene, id);
      assert.ok(Math.abs(result.x - (x + dx)) <= 20, 'breaker moved to within one grid step of drop position');
      return result;
    }

    const moved = await dragAndSave(300, 419, -100);
    async function checkCanvas(x, y) {
      const [center, top, bottom] = await canvas.evaluate((svg, {id, upper, lower}) => {
        const group = key => svg.querySelector(`[data-element-id="${key}"]`);
        const hit = group(id).querySelector('rect'), box = hit.getBBox();
        const center = new DOMPoint(box.x + box.width / 2, box.y + box.height / 2)
          .matrixTransform(hit.getScreenCTM()).matrixTransform(svg.getScreenCTM().inverse());
        function endpoint(wire, last) {
          const line = group(wire).querySelector('polyline');
          const p = line.points.getItem(last ? line.points.numberOfItems - 1 : 0);
          const world = new DOMPoint(p.x, p.y).matrixTransform(line.getScreenCTM()).matrixTransform(svg.getScreenCTM().inverse());
          return [world.x, world.y];
        }
        return [[center.x, center.y], endpoint(upper, true), endpoint(lower, false)];
      }, {id, ...moved});
      assertPoint(center, [x, y], 'rendered breaker');
      assertPoint(top, [x, y - 30], 'rendered upper connection');
      assertPoint(bottom, [x, y + 30], 'rendered lower connection');
    }
    await checkCanvas(moved.x, moved.y);
    await click('撤销');
    await checkCanvas(300, 419);
    await click('重做');
    await checkCanvas(moved.x, moved.y);
    const tabs = page.getByRole('tablist', {name: '右侧面板'}).getByRole('tab');
    const wiring = tabs.nth(2);
    await wiring.click();
    assert.match(await wiring.innerText(), /接线检查/);
    assert.equal(await wiring.getAttribute('aria-selected'), 'true');

    await page.reload();
    await page.getByLabel('选择画面', {exact: true}).selectOption(draft.saved.scene.screenId);
    await breaker.waitFor();
    assert.equal(draft.reads, 1);
    await checkCanvas(moved.x, moved.y);
    // After reopening, both wires must still follow the breaker on the next edit.
    const reopened = await dragAndSave(moved.x, moved.y, 60);
    await checkCanvas(reopened.x, reopened.y);
    assert.equal(draft.saved.rowVersion, '2');

    // A hand-drawn lead can be detached and re-associated without changing either vertex.
    await wiring.click();
    const panel = page.locator('.sc-property-content');
    await panel.getByText('待核对 0 项').waitFor();
    await click('连线工具');
    function screenPoint(x, y) {
      return canvas.evaluate((svg, pos) => {
        const hit = new DOMPoint(...pos).matrixTransform(svg.getScreenCTM());
        return [hit.x, hit.y];
      }, [x, y]);
    }
    await page.mouse.click(...await screenPoint(701, 256));
    await page.mouse.click(...await screenPoint(568, 389));
    await click('选择工具');
    const handles = canvas.locator('[data-wire-connected=true]');
    await handles.first().waitFor();
    assert.equal(await handles.count(), 2);
    await panel.getByText(/共接 2 条线/).first().waitFor();
    await click('解除终点关联');
    await panel.getByText('终点悬空').click();
    assert.equal(await handles.count(), 1);
    await click('解除起点关联');
    assert.equal(await handles.count(), 0);
    await panel.getByText('待核对 0 项').waitFor();
    await panel.getByRole('button', {name: /关联起点到 母线/}).click();
    await panel.getByRole('button', {name: /关联终点到 断路器 T1/}).click();
    assert.equal(await handles.count(), 2);
    await click('保存草稿');
    await page.getByRole('status').filter({hasText: '画面草稿已保存'}).waitFor();
    const lead = draft.saved.scene.elements.at(-1);
    assert.equal(lead.kind, 'wire');
    assert.equal(lead.endAnchor.terminal, 1);
    assert.equal(lead.startAnchor.elementId, draft.saved.scene.elements.find(item => item.kind === 'busbar').id);
    assert.ok(Math.abs(lead.x - 701) < 2);
    assertPoint([lead.x + lead.points.at(-1).x, lead.y + lead.points.at(-1).y], [568, 389], 'rebound terminal');
    if (process.env.WIRING_SCREENSHOT) await page.screenshot({path: process.env.WIRING_SCREENSHOT});
    const dragEnd = async (x, y) => {
      await canvas.locator('[data-wire-endpoint]').last().hover();
      await page.mouse.down();
      await page.mouse.move(...await screenPoint(x, y), {steps: 8});
      await page.mouse.up();
    };
    await dragEnd(715, 445);
    await panel.getByText(/终点悬空/).waitFor();
    assert.equal(await handles.count(), 1);
    await dragEnd(836, 449);
    assert.equal(await handles.count(), 2);
    await click('保存草稿');
    await page.getByRole('status').filter({hasText: '画面草稿已保存'}).waitFor();
    const target = draft.saved.scene.elements.filter(e => e.kind === 'breaker').at(-1);
    assert.deepEqual(draft.saved.scene.elements.at(-1).endAnchor, {elementId: target.id, terminal: 2});
    await page.keyboard.down('Shift');
    await page.mouse.click(...await screenPoint(826, 419));
    await page.keyboard.up('Shift');
    await click('分组');
    await panel.getByText(/共接 2 条线/).last().click();
    await click('删除');
    assert.equal(await canvas.locator('[data-element-kind="breaker"]').count(), 3);
    assert.equal(await canvas.locator('[data-element-kind="wire"]').count(), 10);
    await click('撤销');
    assert.equal(await canvas.locator('[data-element-kind="wire"]').count(), 11);
    assert.deepEqual(errors, []);
    console.log('Central wiring editor: drag, save, undo/redo, reload, draw, inspect, detach and reconnect passed.');
  } finally {
    await browser.close();
  }
})().catch(error => { console.error(error); process.exitCode = 1; });
