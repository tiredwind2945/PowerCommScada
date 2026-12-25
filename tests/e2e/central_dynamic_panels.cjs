'use strict';
const {chromium} = require('playwright');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const panelResponse = require('./central_panel_fixture.cjs');
const origin = process.env.TEST_ORIGIN || 'http://127.0.0.1:5191';
const output = process.env.PANEL_SCREENSHOTS;
const projectId = 'collector-ui', nodeId = 'node';
const binding = (pointId, unit) => ({nodeId,pointId,unit,property:'value',decimals:1,states:[]});
const values = {power:76.8,temp:68.2,voltage:10.5,current:102.7};
const item = (pointId,value) => ({nodeId,pointId,availability:'current',state:{schemaVersion:1,projectId,nodeId,
  instanceId:'inst',streamId:'stream',sessionEpoch:'1',configRevision:'pub',availability:'current',
  point:{pointId,bindingId:'bind1',channelId:'ch1',sourceGeneration:'1',value:{kind:'float64',value},
    quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:null},
    sourceTime:null,receivedTime:{seconds:String(Math.floor(Date.now()/1000)),nanos:0}}}});

async function drawings() {
  const {createElement, createScene} = await import('../../web/features/screens/model.mjs');
  const root = {...createScene(projectId,'main','中心站 · 运行总览'),width:1360,height:640,background:'#f1f5fa'};
  const draw = (kind,x,y,width,height,props) => root.elements.push({...createElement(kind,x,y),width,height,stroke:'#385476',...props});
  for (const [i,[id,name,unit]] of [['power','有功功率','MW'],['temp','主变温度','℃'],['voltage','母线电压','kV'],['current','进线电流','A']].entries()) {
    const x = 20+i*334;
    draw('rectangle',x,20,318,84,{fill:'#ffffff',stroke:'#dce6f0',strokeWidth:1});
    draw('text',x+15,45,120,34,{text:name});
    draw('value',x+150,51,150,37,{id,text:name,binding:binding(id,unit)});
  }
  const child = createScene(projectId,'east','东站 · 10 kV 配电系统','electrical');
  child.elements.filter(e => e.kind === 'text').find(e => e.text.includes('静态模板')).text='东站 · Ⅰ段母线';
  const meters = child.elements.filter(e => e.kind === 'value').slice(0,3);
  for (const [i,[id,unit]] of [['voltage','kV'],['current','A'],['power','MW']].entries()) meters[i].binding=binding(id,unit);
  meters[2].displayRules=[{match:'all',effect:'highlight',color:'#2476cf',text:'',conditions:[{source:'primary',op:'gt',value:'70'}]}];
  const cycle = createScene(projectId,'cycle','不可嵌入的上级图');
  cycle.elements.push({...createElement('rectangle'),panel:{type:'embed'},linkScreenId:'main'});
  return new Map([root,child,cycle].map(scene => [scene.screenId,{scene,rowVersion:'1'}]));
}

(async () => {
  const browser = await chromium.launch({headless:true, executablePath:process.env.CHROME_BIN || '/usr/bin/google-chrome'});
  const page = await browser.newPage({viewport:{width:1920,height:1080}});
  const errors = [];
  page.on('pageerror',e => errors.push(e.message));
  page.setDefaultTimeout(5000);
  const label = name => page.getByLabel(name,{exact:true});
  const button = name => page.getByRole('button',{name,exact:true});
  const click = name => button(name).click();
  const field = async (name,v) => {await label(name).fill(String(v));await label(name).press('Enter');};
  const move = async (x,y,w,h) => {
    for (const [i,name] of ['图元 X 坐标','图元 Y 坐标','图元宽度','图元高度'].entries()) await field(name,[x,y,w,h][i]);
  };
  async function shot(name,locator=page) {
    if (!output) return;
    await page.mouse.move(1,1);
    await locator.screenshot({path:output+'/'+name+'.png',animations:'disabled'});
  }
  const screens = await drawings();
  const {validateScene} = await import('../../web/features/screens/model.mjs');
  const {elementReferences} = await import('../../web/features/screens/collector.mjs');
  let version = 5, dataRequests = 0, denied = false;
  const sockets = new Map(), counts = {};
  try {
    for (const {scene} of screens.values()) assert.deepEqual(validateScene(scene),[]);
    await page.route('**/api/**',async route => {
      const req = route.request(), url = new URL(req.url());
      const published = url.pathname.endsWith('/published');
      const respond = json => route.fulfill({json:{schemaVersion:1,projectId,revisionId:published?'pub':'draft',
        ...(!published && {revisionRowVersion:String(version)}),...json}});
      if (url.pathname.endsWith('/points')) return respond({nextAfterPointId:null,points:[
        {pointId:'breaker',name:'开关位置',nodes:[nodeId],unit:'',type:'single_point'},
        {pointId:'power',name:'有功功率',nodes:[nodeId],unit:'MW',type:'analog'}]});
      const panel = panelResponse(req.url());
      if (panel) {dataRequests++;return route.fulfill({json:panel});}
      if (req.method() === 'GET') {
        const id = url.searchParams.get('screenId');
        if (id === 'east' && denied) return route.fulfill({status:403,json:{message:'访问受限'}});
        if (id) return respond(screens.get(id));
        return respond({screens:[...screens.values()].map(({scene,rowVersion}) => ({screenId:scene.screenId,name:scene.name,rowVersion}))});
      }
      const input = req.postDataJSON();
      assert.equal(input.expectedRevisionRowVersion,String(version));
      const id = input.scene.screenId;
      assert.equal(input.expectedScreenRowVersion,screens.get(id)?.rowVersion || '0');
      assert.deepEqual(validateScene(input.scene),[]);
      screens.set(id,{scene:input.scene,rowVersion:String(Number(input.expectedScreenRowVersion)+1)});
      version++;
      return respond(screens.get(id));
    });
    await page.routeWebSocket('**/api/v1/screens/subscribe**',ws => {
      const screenId = new URL(ws.url()).searchParams.get('screenId'), {scene,rowVersion} = screens.get(screenId);
      let seq = 0;
      const emit = points => ws.send(JSON.stringify({schemaVersion:1,messageType:seq ? 'ScreenDelta':'ScreenSnapshot',
        sequence:String(++seq),screenId,rowVersion,projectId,revisionId:'pub',deviceKey:'',points}));
      counts[screenId] = (counts[screenId] || 0)+1;
      sockets.set(screenId,{ws,emit});
      emit(elementReferences(scene.elements).map(({pointId}) => item(pointId,values[pointId])));
    });
    await page.goto(origin+'/tests/collector-editor.html?business=central');
    await label('选择画面').selectOption('main');
    await page.locator('.sc-canvas [data-element-id=power]').press('Enter');
    await click('动态显示');
    await label('条件 1 比较值').fill('70');
    await click('添加条件');
    await label('条件 2 来源图元').selectOption('temp');
    await label('条件 2 比较值').fill('65');
    await label('命中效果').selectOption('label');
    await label('标签文字').fill('重载 · 温度偏高');
    await label('模拟值 node / power').fill('76.8');
    await label('模拟值 node / temp').fill('68.2');
    await page.locator('output').filter({hasText:'命中规则 1'}).waitFor();
    await shot('rules');
    await click('应用显示规则');
    await click('历史趋势');
    await label('面板标题').fill('有功功率 · 历史趋势');
    await label('趋势时间范围').selectOption('360');
    await move(760,120,580,260);
    await click('绑定趋势点');
    await click('刷新点目录');
    await label('绑定逻辑点').selectOption(JSON.stringify(['power','node']));
    assert.equal(await label('绑定逻辑点').locator('option').count(),2);
    await click('告警列表');
    await label('面板标题').fill('全站活动告警');
    await label('告警最多行数').selectOption('4');
    await label('告警级别').selectOption('critical');
    await label('告警级别').selectOption('all');
    await move(760,396,580,224);
    await click('嵌入子画面');
    await label('目标画面').selectOption('cycle');
    await page.getByRole('alert').filter({hasText:'循环嵌入'}).waitFor();
    assert.equal(await button('插入画面').isDisabled(),true);
    await label('目标画面').selectOption('east');
    await page.locator('.sc-embed-preview svg.sc-scene').waitFor();
    await shot('embed');
    await click('插入画面');
    await page.getByRole('dialog').waitFor({state:'hidden'});
    await page.locator('[data-panel-kind=embed]').waitFor();
    await move(20,120,724,500);
    await click('保存草稿');
    await page.getByRole('status').filter({hasText:'画面草稿已保存'}).waitFor();
    const scene = screens.get('main').scene;
    assert.deepEqual(scene.elements.filter(e => e.panel).map(e => [e.panel.type,e.x,e.y,e.width,e.height]),
      [['history',760,120,580,260],['alarms',760,396,580,224],['embed',20,120,724,500]]);
    assert.ok(!JSON.stringify(scene).includes('76.8'));
    if (output) for (const id of ['main','east']) fs.writeFileSync(output+'/'+id+'.json',JSON.stringify(screens.get(id).scene,null,2));
    await page.reload();
    await label('选择画面').selectOption('main');
    await page.locator('[data-panel-kind=embed]').waitFor();
    await click('只读预览');
    const ready = type => page.locator('[data-panel-kind='+type+'][data-panel-state=ready]');
    await ready('embed').waitFor();
    assert.equal(await page.locator('[data-panel-state=preview]').count(),2);
    assert.equal(dataRequests,0);
    assert.equal(sockets.size,0);
    await page.goto(origin+'/tests/central-runtime.html');
    for (const kind of ['history','alarms','embed']) await ready(kind).waitFor();
    assert.ok(await ready('history').locator('[data-history-segment]').count() >= 3);
    assert.match(await ready('alarms').textContent(),/T1-Temp/);
    await page.locator('[data-display-effect=label]').waitFor();
    await ready('embed').locator('[data-display-effect=highlight]').waitFor();
    await page.locator('[data-element-id=power]').click();
    await shot('dashboard',page.locator('.central-diagram-page'));
    const main = sockets.get('main');
    main.emit([{nodeId,pointId:'temp',availability:'unavailable',state:null}]);
    await page.locator('[data-display-effect=unknown]').waitFor();
    main.emit([item('temp',50)]);
    await page.locator('[data-display-effect=unknown]').waitFor({state:'hidden'});
    assert.equal(await page.locator('[data-display-effect=label]').count(),0);
    main.emit([item('temp',70)]);
    await page.locator('[data-display-effect=label]').waitFor();
    assert.deepEqual(counts,{main:1,east:1});
    assert.equal(dataRequests,2,'child authorization and WS deltas should not restart panel requests');
    denied = true;
    await sockets.get('east').ws.close({code:1008,reason:'grant changed'});
    await ready('embed').waitFor({state:'hidden'});
    assert.equal(await page.locator('.sc-embedded-scene').count(),0);
    await click('重新同步');
    await page.locator('[data-panel-kind=embed]').filter({hasText:'访问已受限'}).waitFor();
    await ready('alarms').waitFor();
    await page.locator('[data-panel-kind=embed]').click();
    assert.equal(await label('已发布画面').inputValue(),'main');
    denied = false;
    await click('重新同步');
    await ready('embed').waitFor();
    await ready('embed').click();
    await page.waitForFunction(() => document.querySelector('select[aria-label="已发布画面"]').value === 'east');
    // Import the two unbound examples exactly as described in the operator guide.
    await page.goto('about:blank');
    screens.clear();
    await page.goto(origin+'/tests/collector-editor.html?business=central');
    for (const id of ['demo-east','demo-main']) {
      await click(screens.size ? '新建画面' : '选择模板');
      await page.getByText('高级设置 · 画面 ID',{exact:true}).click();
      await label('新建画面 ID').fill(id);
      await click('创建');
      await label('导入场景').setInputFiles(path.resolve(__dirname,'../../contracts/screens/v1/examples/'+id+'.scene.json'));
      await page.getByRole('status').filter({hasText:'场景已导入编辑区'}).waitFor();
      await click('保存草稿');
      await page.getByRole('status').filter({hasText:'画面草稿已保存'}).waitFor();
      assert.equal(elementReferences(screens.get(id).scene.elements).length,0);
    }
    await click('只读预览');
    await ready('embed').waitFor();
    assert.equal(await page.locator('[data-panel-state=unbound]').count(),1);
    assert.deepEqual(errors,[]);
    console.log('Example import, dynamic rules, draft/save/reopen, child cycle, trend gaps, alarms, live updates, revocation and child navigation passed.');
  } catch (e) {
    console.error(e,errors,(await page.locator('body').innerText()).slice(-580));
    await shot('failure');
    process.exitCode = 1;
  } finally {await browser.close();}
})();
