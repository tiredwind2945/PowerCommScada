'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {chromium} = require('playwright');
const output = process.env.MODEL_SCREENSHOTS;
const projectId = 'collector-ui';
const origin = process.env.TEST_ORIGIN || 'http://127.0.0.1:5191';
const points = new Map();
function slot(d,slotId,name,unit,pointId,nodes=['east']) {
  const type = unit ? 'analog' : 'double_point';
  d.slots.push({slotId,name,unit,required:true,allowedPointTypes:[type]});
  d.pointBindings.push({slotId,pointId,bindingId:d.equipmentId+'-'+slotId});
  points.set(pointId,{pointId,name:d.name+' '+name,unit,type,nodes});
}
function device(equipmentId,name,category,code,areaId) {
  const d = {equipmentId,stationId:'s',areaId,name,category,code,description:'',configurationStatus:'ready',
    slots:[],pointBindings:[],attributeDefinitions:[],attributeValues:[]};
  slot(d,'current','相电流','A',equipmentId+'.Ia');
  slot(d,'load','有功功率','MW',equipmentId+'.P',equipmentId === 'd1' ? ['east','west'] : ['east']);
  if (category === 'breaker') slot(d,'pos','开关双点','',equipmentId+'.pos');
  else slot(d,'voltage','线电压','kV',equipmentId+'.V');
  return d;
}
const directory = {
  schemaVersion:1,projectId,stations:[{stationId:'s',name:'东站',code:'E',description:''}],
  areas:['110 kV','10 kV'].map((name,i) => ({areaId:'a'+i,type:'voltageLevel',stationId:'s',parentAreaId:'',
    name,code:'V'+i,sortOrder:i,description:''})),
  equipment:[device('d1','1 号主变','transformer','T01','a0'),device('d2','2 号主变','transformer','T02','a0'),
    device('d3','母联断路器','breaker','QF01','a0'),device('d4','城北线','breaker','101','a1'),
    device('d5','东郊线','breaker','102','a1'),device('d6','港区线','breaker','103','a1')]
};
(async () => {
  const {createScene,validateScene} = await import('../../web/features/screens/model.mjs');
  const {validateDirectory} = await import('../../web/features/equipment/model.mjs');
  assert.deepEqual(validateDirectory(directory),[]);
  const browser = await chromium.launch({headless:true,executablePath:process.env.CHROME_BIN||'/usr/bin/google-chrome'});
  const page = await browser.newPage({viewport:{width:1920,height:1080},acceptDownloads:true});
  page.setDefaultTimeout(6000);
  const errors = [];
  page.on('pageerror',e => errors.push(e.message));
  let scene = createScene(projectId,'main','东站设备监视'), revision = 1, row = 1, writes = 0;
  const label = name => page.getByLabel(name,{exact:true});
  const click = name => page.getByRole('button',{name,exact:true}).click();
  const dialog = page.getByRole('dialog');
  const shot = async name => {
    if (!output) return;
    await page.mouse.move(2,2);
    await page.screenshot({path:output+'/'+name+'.png',animations:'disabled'});
  };
  const open = async () => {
    await page.goto(origin+'/tests/collector-editor.html?business=central',{timeout:30000});
    await label('选择画面').selectOption('main');
    await page.locator('.sc-canvas svg.sc-scene').waitFor();
  };
  const save = async () => {
    const response = page.waitForResponse(res => res.request().method() === 'PUT');
    await click('保存草稿');
    assert.equal((await response).status(),200);
  };
  const member = (id,role,slotId) => scene.elements.find(e => e.equipmentId === id && e.modelRef.role === role && e.modelRef.slotId === slotId);
  const apply = async () => {
    await click('应用所选变更');
    await dialog.waitFor({state:'hidden'});
  };
  try {
    await page.route('**/api/**',route => {
      const req = route.request(), url = new URL(req.url());
      const reply = data => route.fulfill({json:{schemaVersion:1,projectId,revisionId:'draft',
        revisionRowVersion:String(revision),...data}});
      if (url.pathname === '/api/v1/screens/points') {
        const q = url.searchParams.get('search') || '';
        const items = [...points.values()].filter(p => p.pointId.includes(q)).sort((a,b) => a.pointId < b.pointId ? -1 : 1);
        return reply({points:items,nextAfterPointId:null});
      }
      if (url.pathname === '/api/v1/equipment/draft') return reply({rowVersion:'1',directory});
      assert.equal(url.pathname,'/api/v1/screens/draft');
      if (req.method() === 'PUT') {
        const body = req.postDataJSON();
        assert.equal(body.expectedScreenRowVersion,String(row));
        assert.equal(body.expectedRevisionRowVersion,String(revision));
        assert.deepEqual(validateScene(body.scene),[]);
        scene = body.scene;
        revision++;row++;writes++;
      } else if (!url.searchParams.has('screenId')) {
        return reply({screens:[{screenId:scene.screenId,name:scene.name,rowVersion:String(row)}]});
      }
      return reply({scene,rowVersion:String(row)});
    });
    await open();
    await click('模型成图');
    await label('采集来源 d1.P').selectOption('west');
    await dialog.getByText('变压器 · 3 / 3 槽已匹配',{exact:false}).first().waitFor();
    await shot('model-generate');
    await apply();
    assert.equal(writes,0);
    const items = page.locator('.sc-canvas [data-element-kind=value]');
    assert.equal(await items.count(),18);
    await click('撤销');
    assert.equal(await items.count(),0);
    await click('重做');
    await save();
    assert.equal(member('d1','slotValue','load').binding.nodeId,'west');
    if (output) fs.writeFileSync(output+'/model-initial.json',JSON.stringify(scene));
    const before = member('d1','slotValue','current');
    const title = member('d2','title');
    title.text = '保留人工标题';
    for (const e of scene.elements.filter(e => e.equipmentId === 'd1')) e.x += 5;
    const first = directory.equipment[0];
    first.name = '1 号主变（扩建）';
    slot(first,'temp','顶层油温','℃','temp');
    points.set('replaced',{...points.get('d1.Ia'),pointId:'replaced'});
    first.pointBindings[0].pointId = 'replaced';
    directory.equipment[1].name = '2 号变压器';
    directory.equipment.pop();
    directory.equipment.push(device('d7','新城线','breaker','104','a1'));
    revision++;row++;
    await open();
    await click('图模校验');
    await dialog.getByText(/当前点位不一致/).first().waitFor();
    await shot('model-audit');
    const report = page.waitForEvent('download');
    await click('导出报告');
    const result = JSON.parse(fs.readFileSync(await (await report).path()));
    assert(result.issues.some(issue => issue.code === 'missingDevice'));
    assert(result.issues.some(issue => issue.code === 'slotMismatch'));
    await click('结束校验');
    await click('增量更新');
    await label('选择设备 新城线').check();
    const conflict = dialog.getByRole('checkbox',{name:/^冲突/});
    const gone = dialog.getByRole('checkbox',{name:/^移除/});
    assert.equal(await conflict.isChecked(),false);
    assert.equal(await gone.isChecked(),false);
    await gone.check();
    await shot('model-delta');
    await apply();
    await save();
    const after = member('d1','slotValue','current');
    assert.equal(after.id,before.id);
    assert.equal(after.x,before.x);
    assert.equal(after.binding.pointId,'replaced');
    assert.equal(member('d1','slotValue','load').binding.nodeId,'west');
    assert.equal(member('d1','slotValue','temp').binding.pointId,'temp');
    assert.equal(member('d2','title').text,title.text);
    assert(!member('d6','frame'));
    assert(member('d7','frame'));
    if (output) fs.writeFileSync(output+'/model-updated.json',JSON.stringify(scene));
    await open();
    await shot('model-editor');
    await click('增量更新');
    await conflict.check();
    revision++;
    await click('应用所选变更');
    await dialog.getByText(/版本已变/).waitFor();
    assert.equal(writes,2);
    await click('取消');
    await open();
    await click('图模校验');
    await dialog.locator('.sc-model-table').waitFor();
    await page.evaluate(async () => (await import('/shared/lifecycle/authority-events.mjs')).invalidateAuthorityViews());
    await dialog.getByText(/授权已变化/).waitFor();
    assert.equal(await dialog.locator('.sc-model-devices').count(),0);
    await click('取消');
    await click('旧图转换');
    await label('选择旧图文件').setInputFiles(path.resolve(__dirname,'../fixtures/legacy/p4-symbols.g'));
    await dialog.locator('.sc-legacy-preview svg.sc-scene').waitFor();
    await shot('model-legacy');
    await click('应用到编辑区');
    await dialog.waitFor({state:'hidden'});
    await page.locator('.sc-canvas [data-element-kind=breaker]').first().click();
    await click('关联设备');
    await label('关联目标设备').selectOption('d3');
    await click('应用关联');
    await dialog.waitFor({state:'hidden'});
    await save();
    assert.equal(scene.elements.find(e => e.kind === 'breaker').equipmentId,'d3');
    assert.equal(scene.elements.filter(e => e.kind === 'wire').length,2);
    assert(!scene.elements.some(e => e.binding));
    if (output) fs.writeFileSync(output+'/model-legacy.json',JSON.stringify(scene));
    assert.deepEqual(errors,[]);
    console.log('模型成图、图模校验、增量更新、保留手工修改、版本失效与撤销重做通过');
  } catch (error) {
    console.error(error.message,errors, (await dialog.textContent({timeout:500}).catch(()=>'' )).slice(-500));
    await shot('model-error');
    throw error;
  } finally {await browser.close();}
})().catch(e => {console.error(e);process.exitCode=1;});
