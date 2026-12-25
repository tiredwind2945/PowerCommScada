'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {chromium} = require('playwright');
const output = process.env.PRIMARY_SCREENSHOTS;
const origin = process.env.TEST_ORIGIN || 'http://127.0.0.1:5191';
const projectId = 'collector-ui', stationId = 'east';

function model() {
  const directory = {schemaVersion:1,projectId,
    stations:[{stationId,name:'东站',code:'E',description:''}],
    areas:[],equipment:[],primaryWiring:{schemaVersion:1,nodes:[],devices:[]}};
  const {nodes,devices} = directory.primaryWiring;
  function add(equipmentId,name,kind,...connections) {
    directory.equipment.push({stationId,equipmentId,category:kind,areaId:'',code:equipmentId,name,
      description:'',configurationStatus:'ready',slots:[],pointBindings:[],attributeDefinitions:[],attributeValues:[]});
    if (connections.length) devices.push({equipmentId,kind,terminals:connections.map((nodeId,i) =>
      ({terminalId:'pin'+(i+1),number:i+1,nodeId,name:'端子 '+(i+1)}))});
  }
  nodes.push({stationId,nodeId:'HV',kind:'busbar',name:'进线母线',voltageV:110000},
    {stationId,nodeId:'LV',kind:'busbar',name:'Ⅰ段母线',voltageV:10000},
    {stationId,nodeId:'J1',kind:'junction',name:'城北分支',voltageV:10000},
    {stationId,nodeId:'J2',kind:'junction',name:'东郊分支',voltageV:10000});
  add('T01','1 号主变','transformer','HV','LV');
  add('Q101','城北线断路器','breaker','LV','J1');
  add('M101','城北泵站','motor','J1');
  add('Q102','东郊线断路器','breaker','LV','J2');
  add('M102','东郊泵站','motor','J2');
  add('Q103','南园线断路器','breaker','LV','');
  add('M103','南园泵站','motor');
  return directory;
}

function checkLeads(scene,directory,anchorPosition) {
  const wires = scene.elements.filter(e => e.primaryRef?.role === 'lead');
  const elements = new Map(scene.elements.map(e => [e.id,e]));
  let connected = 0;
  for (const d of directory.primaryWiring.devices) for (const t of d.terminals) {
    const matches = wires.filter(w => w.equipmentId === d.equipmentId && w.primaryRef.terminalId === t.terminalId);
    assert.equal(matches.length,t.nodeId ? 1 : 0);
    if (!t.nodeId) continue;
    connected++;
    const [wire] = matches;
    assert.equal(wire.primaryRef.nodeId,t.nodeId);
    const device = elements.get(wire.startAnchor.elementId), node = elements.get(wire.endAnchor.elementId);
    assert.equal(device.equipmentId,d.equipmentId);
    assert.equal(device.kind,d.kind);
    assert.equal(wire.startAnchor.terminal,t.number);
    assert.equal(node.primaryRef.nodeId,t.nodeId);
    for (const [index,target,anchor] of [[0,device,wire.startAnchor],[-1,node,wire.endAnchor]]) {
      const point = wire.points.at(index), world = anchorPosition(target,anchor);
      assert(Math.hypot(world.x-wire.x-point.x,world.y-wire.y-point.y)<1e-5);
    }
  }
  assert.equal(wires.length,connected);
  return connected;
}

(async () => {
  const {createScene,validateScene,moveElements} = await import('../../web/features/screens/model.mjs');
  const {validateDirectory} = await import('../../web/features/equipment/model.mjs');
  const {anchorPosition} = await import('../../web/features/screens/wire-anchors.mjs');
  let directory = model(), scene = createScene(projectId,'single','东站一次接线图');
  scene.width = 760;scene.height = 690;
  assert.deepEqual(validateDirectory(directory),[]);
  const browser = await chromium.launch({headless:true,executablePath:process.env.CHROME_BIN || '/usr/bin/google-chrome'});
  const page = await browser.newPage({viewport:{width:1920,height:1080}});
  page.setDefaultTimeout(8000);
  const errors = [];
  page.on('pageerror',e => errors.push(e.message));
  const dialog = page.getByRole('dialog');
  const label = name => page.getByLabel(name,{exact:true});
  const button = name => page.getByRole('button',{name,exact:true});
  const click = name => button(name).click();
  const lead = (id,n) => scene.elements.find(e => e.equipmentId === id && e.primaryRef?.role === 'lead' && e.startAnchor.terminal === n);
  const symbol = id => scene.elements.find(e => e.equipmentId === id && e.primaryRef?.role === 'device');
  const shot = async name => {
    if (!output) return;
    await page.mouse.move(2,2);
    await page.screenshot({path:path.join(output,'primary-'+name+'.png'),animations:'disabled'});
  };
  const open = async () => {
    await page.goto(origin+'/tests/collector-editor.html?business=central',{timeout:30000});
    await label('选择画面').selectOption('single');
    await page.locator('.sc-canvas svg.sc-scene').waitFor();
  };
  const apply = async () => {
    await click('应用到编辑区');
    await dialog.waitFor({state:'hidden'});
  };
  const save = async name => {
    const response = page.waitForResponse(res => res.request().method()==='PUT' && res.url().includes('/screens/draft'));
    await click('保存草稿');
    assert.equal((await response).status(),200);
    if (output) {
      fs.writeFileSync(path.join(output,'primary-'+name+'.json'),JSON.stringify(scene));
      fs.writeFileSync(path.join(output,'primary-'+name+'.directory.json'),JSON.stringify(directory));
    }
  };
  const assign = async (equipmentId,number,nodeName) => {
    const select = label('接入节点 '+equipmentId+' T'+number);
    const value = await select.locator('option').filter({hasText:nodeName}).getAttribute('value');
    assert(value);
    await select.selectOption(value);
    return value;
  };

  let revision = 1, screenRow = 1, directoryRow = 1, readBack = 0;
  const operations = new Set();
  try {
    await page.route('**/api/**',route => {
      const req = route.request(), url = new URL(req.url());
      const reply = data => route.fulfill({json:{schemaVersion:1,projectId,revisionId:'draft',
        revisionRowVersion:String(revision),...data}});
      if (url.pathname === '/api/v1/screens/points') return reply({points:[],nextAfterPointId:null});
      if (req.method() === 'PUT') {
        const body = req.postDataJSON();
        assert.equal(body.projectId,projectId);
        assert.equal(body.revisionId,'draft');
        assert.equal(body.expectedRevisionRowVersion,String(revision));
        if (url.pathname === '/api/v1/equipment/draft') {
          assert.equal(body.expectedDirectoryRowVersion,String(directoryRow));
          assert(body.operationId && !operations.has(body.operationId));
          operations.add(body.operationId);
          assert.deepEqual(validateDirectory(body.directory),[]);
          assert.deepEqual(body.directory.equipment.slice(0,directory.equipment.length),directory.equipment);
          assert.equal(body.directory.equipment.length,directory.equipment.length+(operations.size===4 ? 1 : 0));
          directory = body.directory;
          revision++;directoryRow++;
          return reply({operationId:body.operationId,directoryRowVersion:String(directoryRow),
            contentSha256:'a'.repeat(64),replayed:false});
        }
        assert.equal(url.pathname,'/api/v1/screens/draft');
        assert.equal(body.expectedScreenRowVersion,String(screenRow));
        assert.deepEqual(validateScene(body.scene),[]);
        scene = body.scene;
        revision++;screenRow++;
        return reply({scene,rowVersion:String(screenRow)});
      }
      if (url.pathname === '/api/v1/equipment/draft') {
        readBack = directoryRow;
        return reply({rowVersion:String(directoryRow),directory});
      }
      assert.equal(url.pathname,'/api/v1/screens/draft');
      if (url.searchParams.get('screenId') === scene.screenId) return reply({scene,rowVersion:String(screenRow)});
      return reply({screens:[{screenId:scene.screenId,name:scene.name,rowVersion:String(screenRow)}]});
    });

    const wires = page.locator('.sc-canvas [data-element-kind=wire]');
    const previewWires = dialog.locator('.sc-primary-paper [data-element-kind=wire]');
    const saveModel = async expected => {
      await click('保存接线模型');
      await dialog.getByText(/一次接线模型已保存/).waitFor();
      assert.equal(directoryRow,expected);
      assert.equal(readBack,expected);
      assert.equal(operations.size,expected-1);
    };

    await open();
    await click('一次接线模型');
    assert.equal(await label('一次接线站点').inputValue(),stationId);
    await label('新增节点电压').fill('10000');
    await click('新增连接点');
    await label('节点名称 5').fill('南园分支');
    await label('设备类型 M103').selectOption('motor');
    await label('端子名称 M103 T1').fill('进线端');
    const junction = await assign('Q103',2,'南园分支');
    await label('接入节点 M103 T1').selectOption(junction);
    // A switch cannot bridge unequal voltages. Editing a node must recheck all its pins.
    await label('节点电压 5').fill('35000');
    await dialog.getByText(/电压不同/).first().waitFor();
    assert(await button('保存接线模型').isDisabled());
    await label('节点电压 5').fill('10000');
    await shot('terminals');
    await click('单线图预览');
    await previewWires.first().waitFor({state:'attached'});
    assert.equal(await previewWires.count(),11);
    assert(await button('应用到编辑区').isDisabled());
    assert.equal(directoryRow,1);
    await click('编辑模型');
    await saveModel(2);
    assert.equal(screenRow,1);
    assert.equal(scene.elements.length,0);
    assert.equal(directory.primaryWiring.devices.find(d => d.equipmentId === 'M103').terminals[0].name,'进线端');
    await shot('preview');
    await apply();
    assert.equal(screenRow,1);
    assert.equal(await wires.count(),11);
    await click('撤销');
    assert.equal(await wires.count(),0);
    await click('重做');
    assert.equal(await wires.count(),11);
    await save('initial');
    assert.equal(scene.elements.length,35);
    assert.equal(checkLeads(scene,directory,anchorPosition),11);
    assert.equal(lead('Q103',2).primaryRef.nodeId,junction);
    assert.equal(lead('Q103',1).primaryRef.nodeId,'LV');
    assert(!scene.elements.some(e => e.binding || e.statusBindings));

    // Model an intervening hand edit on the same revision before reopening the editor.
    scene = moveElements(scene,[symbol('Q102').id],16,4,false);
    symbol('Q102').stroke = '#2563eb';
    const oldTitle = scene.elements.find(e => e.equipmentId === 'Q102' && e.primaryRef.role === 'deviceLabel');
    oldTitle.text = '东郊线 · 人工标注';
    const original = lead('Q103',1);
    original.stroke = '#0e7490';original.strokeWidth = 3;
    const preserved = structuredClone(scene.elements.filter(e => e.primaryRef.role === 'lead' &&
      e.id !== original.id && e.equipmentId !== 'M103'));
    assert.equal(preserved.length,9);
    const shifted = structuredClone(symbol('Q102'));
    revision++;screenRow++;
    await open();
    assert.equal(await wires.count(),11);
    await click('一次接线模型');
    await click('单线图预览');
    await dialog.getByText(/本图与所选站点的接线模型一致/).waitFor();
    assert(await button('应用到编辑区').isDisabled());
    await click('编辑模型');
    await click('新增母线');
    await label('节点名称 6').fill('Ⅱ段母线');
    const secondBus = await assign('Q103',1,'Ⅱ段母线');
    await label('接入节点 M103 T1').selectOption('');
    await saveModel(3);
    assert.equal(screenRow,3);
    assert.equal(await previewWires.count(),10);
    await dialog.getByText('保留 9 条引线').waitFor();
    assert.equal(await label('确认接线变更').isChecked(),false);
    assert(await button('应用到编辑区').isDisabled());
    await label('确认接线变更').check();
    await shot('delta');
    await apply();
    assert.equal(await wires.count(),10);
    await click('撤销');
    assert.equal(await wires.count(),11);
    await click('重做');
    assert.equal(await wires.count(),10);
    await save('updated');
    assert.equal(checkLeads(scene,directory,anchorPosition),10);
    const replacement = lead('Q103',1);
    assert.equal(replacement.primaryRef.nodeId,secondBus);
    assert.notEqual(original.endAnchor.elementId,replacement.endAnchor.elementId);
    for (const key of ['id','stroke','strokeWidth','startAnchor']) assert.deepEqual(replacement[key],original[key]);
    assert(!lead('M103',1));
    assert.deepEqual(symbol('Q102'),shifted);
    assert.deepEqual(scene.elements.find(e => e.id === oldTitle.id),oldTitle);
    for (const wire of preserved) assert.deepEqual(scene.elements.find(e => e.id === wire.id),wire);

    await open();
    assert.equal(await wires.count(),10);
    await shot('editor');
    // Directory changes once before preview and once more before apply.
    // Neither change may silently advance the open screen's compare-and-swap version.
    directory.primaryWiring.nodes[1].name = 'Ⅰ段工作母线';
    directoryRow++;revision++;
    await open();
    await click('一次接线模型');
    await click('单线图预览');
    await dialog.locator('.sc-primary-change').filter({hasText:'改名'}).first().waitFor();
    directoryRow++;revision++;
    await click('应用到编辑区');
    await dialog.getByText(/版本不一致|版本已变化/).waitFor();
    assert.equal(screenRow,4);
    assert.equal(operations.size,2);
    assert.deepEqual(errors,[]);
    console.log('一次接线模型、接线端子与节点、单线图、增量改接与断开、撤销重做、手工修改和版本失效通过');
    // The screen row is still the same. The directory and operator have
    // independently moved Q101.T1 away from the original I-section bus.
    await open();
    const canvas = page.locator('.sc-canvas svg.sc-scene');
    const wireTab = page.getByRole('tablist',{name:'右侧面板'}).getByRole('tab',{name:'接线检查'});
    const selectWire = async (id,n) => {
      await wireTab.click();
      await canvas.locator('[data-element-id="'+lead(id,n).id+'"]').press('Enter');
      await label('一次引线改接节点').waitFor();
    };
    const node = id => scene.elements.find(e => e.primaryRef?.role==='node' && e.primaryRef.nodeId===id);
    const pin = (id,n) => directory.primaryWiring.devices.find(e => e.equipmentId===id).terminals.find(t => t.number===n);
    await selectWire('Q101',1);
    const tap = anchorPosition(node(secondBus),{elementId:node(secondBus).id,busRatio:.7});
    const destination = await canvas.evaluate((svg,p) => {
      const hit = new DOMPoint(p.x,p.y).matrixTransform(svg.getScreenCTM());
      return [hit.x,hit.y];
    },tap);
    await canvas.locator('[data-wire-endpoint]').last().hover();
    await page.mouse.down();
    await page.mouse.move(...destination,{steps:8});
    await page.mouse.up();
    assert.equal(await label('一次引线改接节点').inputValue(),node(secondBus).id);
    await click('撤销');
    assert.equal(await label('一次引线改接节点').inputValue(),node('LV').id);
    await label('一次引线改接节点').selectOption(node(secondBus).id);
    pin('Q101',1).nodeId='J2';
    pin('Q102',1).nodeId=secondBus;
    revision++;directoryRow++;
    await click('图模同步');
    const conflict = label('处理 城北线断路器 · T1');
    await conflict.waitFor();
    assert.equal(await conflict.inputValue(),'');
    assert.equal(await label('处理 东郊线断路器 · T1').inputValue(),'model');
    assert(await button('预览同步结果').isDisabled());
    await shot('sync-conflict');
    await conflict.selectOption('drawing');
    await click('预览同步结果');
    await label('确认同步结果').check();
    await shot('sync-preview');
    // Concurrent change after preview must invalidate choices and not write.
    revision++;directoryRow++;
    await click('保存模型并应用到编辑区');
    await dialog.getByText(/比对后工程/).waitFor();
    assert.equal(operations.size,2);
    await click('重新比对');
    await conflict.waitFor();
    assert.equal(await conflict.inputValue(),'');
    await conflict.selectOption('drawing');
    await click('预览同步结果');
    await label('确认同步结果').check();
    await click('保存模型并应用到编辑区');
    await dialog.waitFor({state:'hidden'});
    assert.equal(operations.size,3);
    assert.equal(pin('Q101',1).nodeId,secondBus);
    assert.equal(lead('Q101',1).primaryRef.nodeId,'LV');
    await save('sync-merged');
    assert.equal(checkLeads(scene,directory,anchorPosition),10);
    assert.equal(lead('Q101',1).primaryRef.nodeId,secondBus);
    assert.equal(lead('Q102',1).primaryRef.nodeId,secondBus);

    // Start with an ordinary hand drawn sheet. Device symbols retain their
    // directory association except for M101. The first lead is drawn backwards.
    const oldNodes = new Map(scene.elements.filter(e => e.primaryRef?.role==='node')
      .map(e => [e.id,directory.primaryWiring.nodes.find(n => n.nodeId===e.primaryRef.nodeId)]));
    const originalDevice = symbol('M101').id;
    const newSymbol = symbol('M103').id;
    const reversed = lead('Q101',1).id;
    scene.elements=scene.elements.map(({primaryRef,...e}) => {
      if (primaryRef?.role==='lead' || primaryRef?.role==='deviceLabel' || e.id===originalDevice || e.id===newSymbol) delete e.equipmentId;
      if (e.id===reversed) {
        [e.startAnchor,e.endAnchor]=[e.endAnchor,e.startAnchor];e.points.reverse();
      }
      if (oldNodes.has(e.id)) {
        e.text=oldNodes.get(e.id).name;
        if (oldNodes.get(e.id).nodeId==='J1') delete e.electrical;
      }
      return e;
    });
    const manual = structuredClone(scene);
    delete directory.primaryWiring;
    directory.equipment=directory.equipment.filter(d => d.equipmentId!=='M103');
    revision++;directoryRow++;screenRow++;
    assert.deepEqual(validateScene(scene),[]);
    await open();
    await click('一次接线模型');
    await dialog.getByRole('button',{name:'图模同步',exact:true}).click();
    await label('关联设备 '+originalDevice).selectOption('M101');
    await label('关联设备 '+newSymbol).selectOption('+');
    await label('新设备名称 '+newSymbol).fill('南园泵站');
    await label('新设备编码 '+newSymbol).fill('M103');
    const j1=[...oldNodes].find(([,n]) => n.nodeId==='J1')[0];
    await label('反向节点电压 '+j1).fill('10000');
    await shot('sync-reverse');
    await click('核对接线差异');
    assert(await button('预览同步结果').isEnabled());
    await shot('sync-diff');
    await click('预览同步结果');
    await label('确认同步结果').check();
    await click('保存模型并应用到编辑区');
    await dialog.waitFor({state:'hidden'});
    assert.equal(operations.size,4);
    assert.deepEqual(scene,manual);
    await click('撤销');
    assert(await button('保存草稿').isDisabled());
    await click('重做');
    await save('sync-adopted');
    assert.equal(scene.elements.length,manual.elements.length);
    assert.equal(directory.primaryWiring.devices.length,7);
    assert.equal(directory.equipment.at(-1).configurationStatus,'pending');
    assert.equal(directory.equipment.at(-1).code,'M103');
    assert.deepEqual(directory.equipment.at(-1).pointBindings,[]);
    assert.equal(symbol(directory.equipment.at(-1).equipmentId).id,newSymbol);
    assert.equal(directory.primaryWiring.nodes.length,6);
    assert.equal(checkLeads(scene,directory,anchorPosition),10);
    assert.equal(symbol('M101').id,originalDevice);
    assert.equal(lead('Q101',1).id,reversed);
    await open();
    await click('图模同步');
    await dialog.getByText(/按当前选择无需同步/).waitFor();
    assert.equal(operations.size,4);
    assert.deepEqual(errors,[]);
    console.log('一次图反向建模、明确端点、三方比对、逐项冲突、并发拦截、双向合并、撤销与重开通过');
  } catch (e) {
    console.error(e.message,errors,(await dialog.textContent({timeout:500}).catch(() => '')).slice(-700));
    await shot('failure');
    throw e;
  } finally {await browser.close();}
})().catch(e => {console.error(e);process.exitCode=1;});
