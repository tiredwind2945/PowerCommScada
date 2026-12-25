'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {chromium} = require('playwright');
const output = process.env.TOPOLOGY_SCREENSHOTS;
const origin = process.env.TEST_ORIGIN || 'http://127.0.0.1:5191';
const projectId = 'collector-ui', nodeId='node';

function diagram(east) {
  // Exercise the example files, adding only synthetic point bindings.
  const file = east ? 'topology-east.scene.json' : 'topology-main.scene.json';
  const scene = JSON.parse(fs.readFileSync(path.resolve(__dirname,'../../contracts/screens/v1/examples',file)));
  scene.projectId=projectId;
  for (const e of scene.elements) {
    if (e.electrical?.role === 'source') delete e.electrical; // assigned in the editor below
    if (!east && ['bus','meter-value'].includes(e.id))
      e.binding={nodeId,pointId:'voltage',property:'value',unit:'kV',decimals:2,states:[]};
    if (e.kind==='breaker') e.binding={nodeId,pointId:east?'east-'+e.id:e.id,property:'state',unit:'',decimals:0,states:[]};
  }
  return {scene,rowVersion:'1'};
}
function item(pointId,value) {
  const point={pointId,bindingId:'bind',channelId:'channel',sourceGeneration:'1',sourceTime:null,
    receivedTime:{seconds:String(Math.floor(Date.now()/1000)),nanos:0},
    quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:null},
    value:{kind:typeof value === 'number'?'float64':'singlePoint',value}};
  return {nodeId,pointId,availability:'current',state:{schemaVersion:1,projectId,nodeId,instanceId:'instance',
    streamId:'stream',sessionEpoch:'1',configRevision:'pub',availability:'current',point}};
}

(async () => {
  const {validateScene} = await import('../../web/features/screens/model.mjs');
  const {elementReferences} = await import('../../web/features/screens/collector.mjs');
  const browser = await chromium.launch({executablePath:process.env.CHROME_BIN||'/usr/bin/google-chrome',headless:true});
  const page = await browser.newPage({viewport:{width:1920,height:1080}});
  page.setDefaultTimeout(7000);
  const errors = [], sockets = new Map(), scenes = new Map([['main',diagram(false)],['east',diagram(true)]]);
  page.on('pageerror',e => errors.push(e.message));
  const label = name => page.getByLabel(name,{exact:true});
  const button = name => page.getByRole('button',{name,exact:true});
  const click = name => button(name).click();
  const dialog = page.getByRole('dialog');
  const apply = async name => {await click(name);await dialog.waitFor({state:'hidden'});};
  const element = id => page.locator('.sc-canvas [data-element-id="'+id+'"]');
  const energy = (id,state) => page.locator('.central-diagram-canvas [data-element-id="'+id+'"] [data-energy="'+state+'"]').waitFor({state:'attached'});
  const shot = async (name,area=page) => {
    if (!output) return;
    await page.mouse.move(2,2);
    await area.screenshot({path:output+'/'+name+'.png',animations:'disabled'});
  };
  let version=4, batches=0, receipt, denied=false, lose=false, runtime=false;
  try {
    for (const {scene} of scenes.values()) assert.deepEqual(validateScene(scene),[]);
    await page.route('**/api/**',async route => {
      const req=route.request(), url=new URL(req.url()), published=url.pathname.endsWith('/published');
      if (runtime) {
        assert.equal(req.method(),'GET');
        assert.equal(url.pathname,'/api/v1/screens/published');
      }
      const respond = data => route.fulfill({json:{schemaVersion:1,projectId,revisionId:published?'pub':'draft',
        ...(!published && {revisionRowVersion:String(version)}),...data}});
      if (req.method()==='GET') {
        if (url.pathname.endsWith('/batch')) {
          assert.equal(url.searchParams.get('operationId'),receipt.operationId);
          return respond(receipt);
        }
        const id=url.searchParams.get('screenId');
        if (id==='east' && denied) return route.fulfill({status:403,json:{message:'无权读取'}});
        if (id) return respond(scenes.get(id));
        return respond({...(url.searchParams.get('requireComplete')==='true'?{complete:true}:{}),
          screens:[...scenes.values()].map(({scene,rowVersion}) => ({screenId:scene.screenId,name:scene.name,rowVersion}))});
      }
      const data=req.postDataJSON();
      assert.equal(data.expectedRevisionRowVersion,String(version));
      for (const {scene,expectedScreenRowVersion} of data.screens||[data]) {
        assert.deepEqual(validateScene(scene),[]);
        assert.equal(expectedScreenRowVersion,scenes.get(scene.screenId).rowVersion);
        scenes.set(scene.screenId,{scene,rowVersion:String(+expectedScreenRowVersion+1)});
        version++;
      }
      if (!data.screens) return respond(scenes.get(data.scene.screenId));
      assert.equal(data.screens.length,2);batches++;
      receipt={operationId:data.operationId,screens:data.screens.map(({scene}) =>
        ({screenId:scene.screenId,rowVersion:scenes.get(scene.screenId).rowVersion}))};
      return lose ? route.abort('failed') : respond(receipt);
    });
    await page.routeWebSocket('**/api/v1/screens/subscribe**',ws => {
      const screenId=new URL(ws.url()).searchParams.get('screenId'), {scene,rowVersion}=scenes.get(screenId);
      let seq=0;
      const emit = points => ws.send(JSON.stringify({schemaVersion:1,messageType:seq?'ScreenDelta':'ScreenSnapshot',
        sequence:String(++seq),screenId,projectId,revisionId:'pub',rowVersion,deviceKey:'',points}));
      sockets.set(screenId,{ws,emit});
      emit(elementReferences(scene.elements).map(({pointId}) => pointId.endsWith('q3') ?
        {nodeId,pointId,availability:'unavailable',state:null} :
        item(pointId,pointId==='voltage'?10.45:pointId==='alternate'?10:!pointId.endsWith('q4'))));
    });
    const edit = async () => {
      await page.goto(origin+'/tests/collector-editor.html?business=central');
      await label('选择画面').selectOption('main');
      await element('bus').waitFor();
    };
    await edit();
    await click('旧图转换');
    await label('选择旧图文件').setInputFiles(path.resolve(__dirname,'../fixtures/legacy/feeder.g'));
    await dialog.locator('.sc-legacy-preview svg.sc-scene').waitFor();
    const download = page.waitForEvent('download');
    await click('导出转换报告');
    const report = JSON.parse(fs.readFileSync(await (await download).path()));
    assert.equal(report.anchors,12);
    await shot('legacy');
    await apply('应用到编辑区');
    assert.equal(await page.locator('.sc-canvas [data-element-kind=wire]').count(),6);
    await click('撤销');
    await element('bus').press('Enter');
    await click('电气属性');
    await label('电气角色').selectOption('source');
    await label('额定电压').fill('10000');
    await label('带电阈值').fill('6');
    await apply('应用属性');
    await click('保存草稿');
    await page.getByRole('status').filter({hasText:'已保存'}).waitFor();
    await element('out').press('Enter');
    await click('跨图接线');
    await label('对端图元').selectOption('bus');
    await label('接线额定电压').fill('10000');
    await shot('ports');
    await click('分析接线影响');
    await dialog.getByText('新增通路').waitFor();
    assert.equal(batches,0);
    await shot('port-impact');
    await apply('连接并保存两图');
    assert.equal(batches,1);
    const find = (id,eid) => scenes.get(id).scene.elements.find(e => e.id===eid);
    assert.equal(find('east','bus').electrical.peerId,'out');
    assert.equal(find('main','out').electrical.peerId,'bus');
    if (output) for (const [id,doc] of scenes) fs.writeFileSync(output+'/'+id+'.json',JSON.stringify(doc.scene,null,2));
    await click('拓扑分析');
    const simulate = (id,state) => dialog.locator('select[aria-label^="试算 "][aria-label$=" · '+id+'"]').selectOption(state);
    await simulate('voltage','on');
    for(const id of ['q1','q2','q5']) await simulate(id,'on');
    await simulate('q4','off');
    const simulated = (id,state) => dialog.locator('[data-element-id="'+id+'"] [data-energy="'+state+'"]').waitFor({state:'attached'});
    await simulated('lower3','dead');
    await simulated('lower2','unknown');
    await simulated('out','live');
    for (const [id,state] of [['q1','closed'],['q3','unknown'],['q4','open']])
      await dialog.locator('[data-element-id="'+id+'"] [data-switch-state="'+state+'"]').waitFor();
    await shot('simulation');
    await label('分析画面').selectOption('east');
    await simulated('bus','live');
    await label('分析画面').selectOption('main');
    await simulate('q5','off');
    await label('分析画面').selectOption('east');
    await simulated('bus','dead');
    await apply('结束试算');
    assert.equal(await button('保存草稿').isDisabled(),true);
    runtime=true;
    await page.goto(origin+'/tests/central-runtime.html');
    await energy('lower1','live');
    await energy('lower2','unknown');
    await energy('lower3','dead');
    await energy('q4','mixed');
    await energy('out','live');
    await page.locator('.central-diagram-canvas [data-element-id="out"]').press('Enter');
    await button('打开关联画面').waitFor();
    await shot('runtime',page.locator('.central-diagram-page'));
    const trace=page.getByRole('region',{name:'运行供电路径'});
    const inferred=trace.getByText('推定供电路径');
    const possible=trace.getByText('可能路径 · 状态待确认');
    await click('供电路径追踪');
    await inferred.waitFor();
    await page.locator('.central-diagram-canvas [data-element-id="q4"]').press('Enter');
    await label('追踪端子').selectOption('2');
    await trace.getByText(/未找到供电路径/).waitFor();
    await label('追踪端子').selectOption('1');
    await inferred.waitFor();
    await page.locator('.central-diagram-canvas [data-element-id="out"]').press('Enter');
    await click('带电着色');
    await page.locator('[data-energy]').first().waitFor({state:'hidden'});
    await trace.waitFor({state:'detached'});
    await click('带电着色');
    await energy('out','live');
    assert.equal(await trace.count(),0);
    await click('打开关联画面');
    await page.waitForFunction(() => document.querySelector('select[aria-label="已发布画面"]').value==='east');
    await energy('bus','live');
    await page.locator('.central-diagram-canvas [data-element-id="bus"].sc-element-selected').waitFor();
    await click('供电路径追踪');
    await inferred.waitFor();
    await trace.getByText('中心站 · Ⅰ段母线').waitFor();
    await trace.getByText('东站 · Ⅱ段母线').waitFor();
    assert.equal(await trace.getByRole('button',{name:/主变进线/}).count(),0);
    await trace.getByRole('button',{name:/东站受电/}).click();
    await page.locator('.central-diagram-canvas [data-element-id="bus"]:focus').waitFor();
    if (process.env.POWER_SCREENSHOTS) {
      await page.mouse.move(2,2);
      await page.locator('.central-diagram-page').screenshot({
        path:path.join(process.env.POWER_SCREENSHOTS,'power-live.png'),animations:'disabled'});
    }
    sockets.get('main').emit([{nodeId,pointId:'q5',availability:'unavailable',state:null}]);
    await possible.waitFor();
    await trace.locator('li[data-pending=true]').filter({hasText:'q5'}).waitFor();
    sockets.get('main').emit([item('q5',false)]);
    await energy('bus','dead');
    await trace.getByText(/未找到供电路径/).waitFor();
    sockets.get('main').emit([item('q5',true)]);
    await energy('bus','live');
    await inferred.waitFor();
    const invalid=item('voltage',11);
    invalid.state.point.quality.validity='bad';
    sockets.get('main').emit([invalid]);
    await energy('bus','unknown');
    await possible.waitFor();
    sockets.get('main').emit([item('voltage',10)]);
    await energy('bus','live');
    await inferred.waitFor();
    denied=true;
    await sockets.get('main').ws.close({code:1008,reason:'scope changed'});
    await energy('bus','unknown');
    await trace.waitFor({state:'detached'});
    await click('供电路径追踪');
    await trace.getByText(/未找到供电路径/).waitFor();
    assert(!/中心站|主变进线/.test(await trace.innerText()));
    denied=false;
    // With a second supply in the published fixture a low source measurement
    // can coexist with a path from the far end. Do not modify either draft.
    const original=scenes.get('east');
    scenes.set('east',structuredClone(original));
    Object.assign(find('east','load4'),{kind:'acSource',text:'东站备用电源',
      electrical:{role:'source',terminal:1,voltageV:10000,threshold:6},
      binding:{nodeId,pointId:'alternate',property:'value',unit:'kV',decimals:2,states:[]}});
    assert.deepEqual(validateScene(scenes.get('east').scene),[]);
    await page.goto(origin+'/tests/central-runtime.html');
    await energy('out','live');
    await page.locator('.central-diagram-canvas [data-element-id="bus"]').press('Enter');
    await click('供电路径追踪');
    await label('供电来源').selectOption({index:1});
    await trace.locator('li').filter({hasText:'东站备用电源'}).waitFor();
    sockets.get('main').emit([item('voltage',0)]);
    await trace.getByText(/反送/).first().waitFor();
    await trace.getByText(/东站备用电源/).first().waitFor();
    if (process.env.POWER_SCREENSHOTS) await page.locator('.central-diagram-page').screenshot({
      path:path.join(process.env.POWER_SCREENSHOTS,'power-live-backfeed.png'),animations:'disabled'});
    sockets.get('main').emit([item('q5',false)]);
    await trace.getByText(/未找到供电路径/).waitFor();
    assert(!/反送/.test(await trace.innerText()));
    scenes.set('east',original);
    runtime=false;
    await edit();
    await element('out').press('Enter');
    await click('跨图接线');
    await click('分析接线影响');
    await dialog.getByText('失去通路').waitFor();
    assert.equal(batches,1);
    await shot('port-disconnect');
    lose=true;
    await apply('解除接线并保存两图');
    await click('核查原保存操作');
    await page.getByRole('status').filter({hasText:'原批次已确认'}).waitFor();
    assert.equal(batches,2);
    assert.equal(find('east','bus').electrical.role,'node');
    assert.equal(find('main','out').linkScreenId,undefined);
    assert.deepEqual(errors,[]);
    console.log('Legacy import, loss report, undo, manual supply, ports, simulation, live path and backfeed, revoked peer and lost batch receipt passed.');
  } catch (error) {
    console.error(error,errors,(await page.locator('body').innerText()).slice(-620));
    await shot('failure');
    process.exitCode=1;
  } finally {await browser.close();}
})();
