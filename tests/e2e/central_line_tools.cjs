'use strict';
const assert = require('node:assert/strict');
const {chromium} = require('playwright');
const draftApi = require('./central_editor_fixture.cjs');

async function feederDrawing() {
  const {createScene,createElement} = await import('../../web/features/screens/model.mjs');
  const {arrayCopy,defaultArrayOptions} = await import('../../web/features/screens/array-copy.mjs');
  const template = createScene('example','test','12 回线路编辑','feeder');
  const ids = template.elements.filter(e => e.groupId).map(e => e.id);
  const {scene} = arrayCopy(template,ids,{...defaultArrayOptions(template,ids),total:12,reconnectBus:true});
  scene.elements.find(e => e.kind === 'breaker').binding = {nodeId:'node',pointId:'qf-101',
    states:[{meaning:'open', label:'分', color:'#16803c',value:'1'}, {meaning:'closed', label:'合', color:'#c62828',value:'0'}],
    property:'state',unit:'',decimals:0};
  scene.elements.push({...createElement('motor',190,438),layer:141,id:'branch-motor'},
    {...createElement('rectangle',194,297),width:56,height:54,layer:142,fill:'#e2e8f0'},
    {...createElement('rectangle',880,734),width:104,height:62,layer:143,fill:'#e2e8f0'},
    {...createElement('wire',700,765),id:'crossing',width:540,height:1,
      points:[{x:0,y:0},{x:540,y:0}],layer:144});
  return scene;
}

(async () => {
  const browser = await chromium.launch({headless:true,executablePath:process.env.CHROME_BIN || '/opt/google/chrome/chrome'});
  const page = await browser.newPage({viewport:{width:1920,height:1080}});
  const errors = [];
  page.on('pageerror', e => errors.push(e.message));
  page.setDefaultTimeout(7500);
  async function capture(name) {
    if (!process.env.LINE_SCREENSHOTS) return;
    await page.mouse.move(1,1);
    await page.screenshot({path:process.env.LINE_SCREENSHOTS + '/' + name + '.png', animations:'disabled'});
  }
  try {
    const original = await feederDrawing();
    const draft = await draftApi(page,[{pointId:'qf-101',name:'101 开关位置',nodes:['node'],type:'single_point',unit:''}]);
    const canvas = page.locator('.sc-canvas svg.sc-scene').first();
    const button = name => page.getByRole('button',{name,exact:true});
    const click = name => button(name).click();
    const dialog = page.getByRole('dialog');
    const svgPoint = (x,y) => canvas.evaluate((svg,p) => {
      const v = new DOMPoint(...p).matrixTransform(svg.getScreenCTM());
      return [v.x,v.y];
    },[x,y]);
    const hit = async (x,y) => page.mouse.click(...await svgPoint(x,y));
    const count = kind => canvas.locator('[data-element-kind="' + kind + '"]').count();
    async function save() {
      await click('保存草稿');
      await page.getByRole('status').filter({hasText:'画面草稿已保存'}).waitFor();
      return draft.saved.scene;
    }
    const apply = async (name='应用修改') => {
      await click(name);
      await dialog.waitFor({state:'hidden'});
    };
    await page.goto((process.env.TEST_ORIGIN || 'http://127.0.0.1:5190') + '/tests/collector-editor.html?business=central');
    await click('选择模板');
    await dialog.getByText('标准出线间隔',{exact:true}).click();
    await dialog.getByRole('button',{name:'创建',exact:true}).click();
    await page.getByLabel('导入场景',{exact:true}).setInputFiles({name:'12.json',mimeType:'application/json',
      buffer:Buffer.from(JSON.stringify(original))});
    await page.getByRole('status').filter({hasText:'场景已导入编辑区'}).waitFor();
    await click('适应画布');
    await page.getByRole('tab',{name:'接线检查'}).click();
    await hit(135,212);
    await click('添加分支节点');
    await dialog.getByLabel('距段首（%）').fill('1');
    assert.equal(await button('应用修改').isDisabled(),true);
    await dialog.getByLabel('距段首（%）').fill('50');
    await capture('branch');
    await apply();
    assert.equal(await count('junction'),1);
    assert.equal(await count('wire'),38);
    await click('撤销');
    assert.equal(await count('junction'),0);
    assert.equal(await count('wire'),37);
    await click('重做');
    assert.equal(await count('junction'),1);
    await hit(135,212);
    await page.getByLabel('自动避障',{exact:true}).check();
    await click('从此节点接线');
    await page.mouse.move(...await svgPoint(222,438));
    await canvas.locator('[data-wire-preview="routed"]').waitFor({state:'attached'});
    const proposal = await canvas.locator('[data-wire-preview="routed"] polyline').getAttribute('points');
    await capture('drawing');
    await hit(222,438);
    await click('选择工具');
    const branched = await save();
    const node = branched.elements.find(e => e.kind === 'junction');
    const incident = scene => scene.elements.filter(e => [e.startAnchor,e.endAnchor].some(a => a?.elementId === node.id));
    assert.equal(incident(branched).length,3);
    const spur = incident(branched).at(-1);
    assert.equal(spur.endAnchor.elementId,'branch-motor');
    assert.ok(spur.points.length > 2);
    assert.deepEqual(proposal.split(' ').map(p => p.split(',').map(Number)),spur.points.map(p => [p.x+spur.x,p.y+spur.y]));
    await hit(135,212);
    await page.getByText('分支节点 · 已接 3 条线',{exact:true}).waitFor();
    await capture('connected');
    await page.getByLabel('自动避障',{exact:true}).uncheck();
    await hit(135,448);
    await click('断线插入设备');
    await dialog.getByLabel('设备类型').selectOption('fuse');
    await click('对比原图');
    await click('查看修改');
    await capture('insert');
    await apply();
    const inserted = await save();
    const fuse = inserted.elements.find(e => e.kind === 'fuse');
    assert.ok(fuse && fuse.drawingLayerId === 'feeders');
    assert.equal(inserted.elements.filter(e => [e.startAnchor,e.endAnchor].some(a => a?.elementId === fuse.id)).length,2);
    await hit(135,388);
    await click('兼容换型');
    await dialog.getByLabel('换为').selectOption('drawiconSwitch');
    await capture('swap');
    await apply();
    const replaced = await save();
    const breaker = original.elements.find(e => e.kind === 'breaker');
    const upgraded = replaced.elements.find(e => e.id === breaker.id);
    assert.deepEqual(upgraded,{...breaker,kind:'drawiconSwitch'});
    assert.ok(replaced.elements.some(e => e.endAnchor?.elementId === breaker.id && e.endAnchor.terminal === 0));
    assert.ok(replaced.elements.some(e => e.startAnchor?.elementId === breaker.id && e.startAnchor.terminal === 1));
    await hit(740,765);
    await click('线路避障');
    await dialog.getByLabel(/避障净距/).fill('100');
    await dialog.getByRole('alert').waitFor();
    assert.ok(await button('应用路线').isDisabled());
    await dialog.getByLabel(/避障净距/).fill('8');
    await dialog.getByText(/将调整 1 条连线/).waitFor();
    await capture('route');
    await apply('应用路线');
    const final = await save();
    const crossing = final.elements.find(e => e.id === 'crossing');
    assert.ok(crossing.points.some(p => p.y <= -39 || p.y >= 39));
    assert.equal(incident(final).length,3);
    await page.reload();
    await page.getByLabel('选择画面',{exact:true}).selectOption(final.screenId);
    await canvas.locator('[data-element-kind="junction"]').waitFor();
    assert.equal(await count('wire'),40);
    assert.equal(await count('drawiconSwitch'),1);
    assert.equal(await count('fuse'),1);
    await page.getByRole('tab',{name:'接线检查'}).click();
    await page.getByText('待核对 0 项').waitFor();
    await click('适应画布');
    const [x,y] = await svgPoint(285,329);
    const box = await canvas.boundingBox();
    await page.locator('.sc-symbol-grid').getByRole('button',{name:'断路器',exact:true}).dragTo(canvas,
      {targetPosition:{x:x-box.x,y:y-box.y}});
    assert.equal(await dialog.getByLabel('设备类型').inputValue(),'breaker');
    await apply('取消');
    assert.equal(await count('wire'),40);
    assert.ok(await button('保存草稿').isDisabled());
    if (process.env.LINE_SCREENSHOTS)
      require('node:fs').writeFileSync(process.env.LINE_SCREENSHOTS + '/final.json',JSON.stringify(final));
    assert.deepEqual(errors,[]);
    console.log('12 feeders: junction, new branch, auto routing, wire split, pin remap, reroute, undo and reload passed.');
  } catch (error) {
    await capture('failure');
    console.error(errors.slice(0,4), (await page.locator('body').innerText()).slice(-450));
    throw error;
  } finally {await browser.close();}
})().catch(e => {console.error(e);process.exitCode = 1;});
