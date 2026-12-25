'use strict';
// Exercise the actual editor against isolated draft and joint-save endpoints.
const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');
const {chromium}=require('playwright');
const out=process.env.STANDARD_SCREENSHOTS;
const origin=process.env.TEST_ORIGIN || 'http://127.0.0.1:5191';
const projectId='collector-ui',revisionId='draft',stationId='qx';
const screenId='main';
const measured=process.argv.includes('--measurements');
const versions=process.argv.includes('--versions');
const split=process.argv.includes('--station-split');
const emptyStation=split && process.argv.includes('--empty-station');
const points=new Map();
let revoked=false;
const suffix=split?'split-':versions?'versions-':measured?'measured-':'standard-';
function measure(device,number) {
  const info=[['position','开关位置','',number===102?'enumeration':number%2?'single_point':'double_point'],
    ['current','电流','A','analog'],['power','有功功率','kW','analog']];
  if (number===101) info.push(['reactive','无功功率','kvar','analog'],['voltage','电压','kV','analog']);
  for (const [slotId,name,unit,type] of info) {
    const pointId='qx-'+number+'-'+slotId;
    device.slots.push({slotId,name,unit,allowedPointTypes:[type],required:true});
    device.pointBindings.push({slotId,pointId,bindingId:'bind-'+pointId});
    points.set(pointId,{pointId,name:number+' 回'+name,type,unit,nodes:slotId==='power' && number===101?['east','west']:['east']});
  }
}

function catalog() {
  const equipment=[];
  function device(equipmentId,name,category='breaker') {
    equipment.push({equipmentId,stationId,name,category,areaId:'',code:equipmentId,description:'',
      attributeDefinitions:[],attributeValues:[],slots:[],pointBindings:[],configurationStatus:'ready'});
  }
  device('IN1','1 号进线');device('IN2','2 号进线');device('SEC',versions?'母联开关':'分段开关');
  if (versions) {
    device('BR','桥断路器');
    for (const i of [1,2]) {
      device('T'+i,i+' 号主变','threeWindingTransformer');
      device('FU'+i,i+' 号熔断器','fuse');
      device('PT'+i,i+' 号电压互感器','voltageTransformer');
      device('ES'+i,i+' 号接地开关','earthingSwitch');
    }
  }
  for (let number=101;number<=113;number++) {
    device('QS'+number,number+' 隔离','disconnector');
    device('QF'+number,number+' 出线');
    if (measured) measure(equipment.at(-1),number);
    if (versions) {
      device('QS'+number+'B',number+' Ⅱ母隔离','disconnector');
      device('QS'+number+'L',number+' 线路隔离','disconnector');
    }
  }
  return {schemaVersion:1,projectId,stations:[{stationId,name:'青溪变电站',code:'QX',description:''}],areas:[],equipment};
}

(async()=>{
  const {createScene,validateScene}=await import('../../web/features/screens/model.mjs');
  const {validateDirectory}=await import('../../web/features/equipment/model.mjs');
  const {primaryIssues}=await import('../../web/features/screens/primary-references.mjs');
  const {planPrimaryUpdate}=await import('../../web/features/screens/primary-update.mjs');
  const {validateSplitSheets}=await import('../../web/features/screens/station-split.mjs');
  const {ports}=await import('../../web/features/screens/electrical-model.mjs');
  const blank=createScene(projectId,screenId,versions?'青溪站 110 kV 主接线图':'青溪站 10 kV 配电图');
  let directory=catalog(),scene=blank,revision=3,dirVersion=1,rowVersion=1;
  const snapshots=new Map(),receipts=new Map();
  const created=new Map(),readback=new Set();
  if (split) {
    const {generateStationSplit}=await import('../acceptance/generate_station_split.mjs');
    const data=await generateStationSplit(projectId);
    directory=data.original;
    for (const point of data.points) points.set(point.pointId,point);
  }
  const version=()=>({schemaVersion:1,projectId,revisionId,revisionRowVersion:String(revision)});
  const row=()=>({screenId,rowVersion:String(rowVersion)});
  const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_BIN||'/usr/bin/google-chrome'});
  const page=await browser.newPage({viewport:process.env.COMPACT_DESKTOP?{width:1366,height:768}:{width:1920,height:1080}});
  page.setDefaultTimeout(7500);
  const errors=[];
  page.on('pageerror',e=>errors.push(e.message));
  const dialog=page.getByRole('dialog');
  const label=name=>page.getByLabel(name,{exact:true});
  const button=name=>page.getByRole('button',{name,exact:true});
  const click=async name=>button(name).click();
  const ready=async name=>dialog.getByText(name).first().waitFor();
  async function shot(name) {
    if(!out)return;
    fs.mkdirSync(out,{recursive:true});
    await page.mouse.move(2,2);
    await page.screenshot({path:path.join(out,suffix+name+'.png'),animations:'disabled'});
  }
  async function open() {
    await page.goto(origin+'/tests/collector-editor.html?business=central',{timeout:30000});
    if (emptyStation) {
      await page.locator('.sc-first-screen').waitFor();
    } else {
      await label('选择画面').selectOption(screenId);
      await page.locator('.sc-canvas svg.sc-scene').waitFor();
    }
    if (split) {
      await click('整站拆图与复用');
      await label('成图方式').waitFor();
      return;
    }
    await click('一次接线模型');
    if (versions) {
      await click('方案版本与复杂接线');
      await label('方案来源').waitFor();
      return;
    }
    await click('按标准方案成图');
    await label('接线方式').waitFor();
  }
  const checkMeasure=(count)=>{
    assert.equal(scene.elements.filter(e=>e.binding).length,count*3);
    for (let i=101;i<101+count;i++) for (const slot of ['position','current','power']) {
      const e=scene.elements.find(e=>e.equipmentId==='QF'+i && e.bindingSlot?.key===slot);
      assert.equal(e.binding.pointId,'qx-'+i+'-'+slot);
      assert.equal(e.binding.nodeId,slot==='power' && i===101?'west':'east');
      if (slot==='position') assert.deepEqual(e.binding.states.map(s=>s.meaning),['open','closed']);
    }
  };
  async function match(first) {
    await click('智能测点匹配');
    await ready(first?/已选用 0 \/ 36/:/已选用 0 \/ 39.*已保留 36/);
    if (first) {
      await label('显示项目 无功').check();
      await label('显示项目 电压').check();
      await ready(/已选用 0 \/ 60/);
      await label('匹配结果').selectOption('missing');
      await ready('设备未定义对应角色的槽');
      await label('匹配结果').selectOption('');
      await label('显示项目 无功').uncheck();
      await label('显示项目 电压').uncheck();
      await click('核对 Ⅰ段 · 101 回 有功');
      await shot('sources');
      await label('测点与采集来源').selectOption('1');
      await click('核对 Ⅰ段 · 102 回 开关位置');
      await label('分位码').fill('OPEN');
      assert(await button('预览量测布置').isDisabled());
      await label('合位码').fill('CLOSED');
      await shot('mapping');
    }
    await click('采纳唯一匹配（'+(first?23:2)+'）');
    await label('批量分合极性').selectOption('normal');
    await click('确认位置（'+(first?11:1)+'）');
    await ready(first?/已选用 36 \/ 36/:/已选用 3 \/ 39/);
    await shot(first?'accepted':'increment');
    await click('预览量测布置');
    await ready(first?/位置 \+12.*量测 \+24/:/位置 \+1.*量测 \+2/);
    await dialog.locator('button.sc-primary-change').filter({hasText:first?'qx-101-current':'qx-113-current'}).first().click();
    await shot(first?'values':'more');
  }
  async function save(name='joint') {
    assert(await button('进入全站联合预览').isDisabled());
    await label(versions?'确认方案变更':'确认标准成图').check();
    await click('进入全站联合预览');
    await click('预览批量同步');
    await ready('使用已核对的间隔布局和端子接线');
    await label('同步 '+scene.name).uncheck();
    assert(await button('联合保存图模').isDisabled());
    await label('同步 '+scene.name).check();
    await label('确认批量同步').check();
    await shot(name);
    await click('联合保存图模');
    await dialog.waitFor({state:'hidden'});
    await page.getByText(/图模已联合保存/).first().waitFor();
  }
  const member=(id,s=scene)=>s.elements.find(e=>e.equipmentId===id && e.primaryRef?.role==='device');
  const cx=e=>e.x+e.width/2;
  const buses=s=>s.elements.filter(e=>e.kind==='busbar');
  async function rollback() {
    await click('全站校验');
    await click('联合回滚');
    await click('核查联合批次');
    await label('确认联合回滚').check();
    await click('回滚联合批次');
    await dialog.waitFor({state:'hidden'});
  }
  async function versionFlow() {
    const template=label('标准接线方式');
    assert.equal(await template.inputValue(),'double');
    assert.equal(await label('出线回数').inputValue(),'2');
    assert.equal(await label('出线间隔版本').inputValue(),'1');
    await label('主变类型').selectOption('threeWindingTransformer');
    await label('设置 PT 支路').check();
    await label('设置接地支路').check();
    assert.equal(await label('高压侧 (V)').inputValue(),'110000');
    await ready('已选 17 / 17 台');
    await shot('parameters');
    const captions=dialog.locator('.sc-primary-paper [data-element-kind="text"] text');
    const captionY=async name=>(await captions.filter({hasText:name}).boundingBox()).y;
    for (const kind of ['innerBridge','outerBridge']) {
      await template.selectOption(kind);
      assert.equal(await label('Ⅰ段出线回数').inputValue(),'2');
      assert.equal(await label('Ⅱ段出线回数').inputValue(),'2');
      await ready('已选 19 / 19 台');
      await click('预览接线与版本');
      await ready(/19 台设备.*18 个节点.*36 条引线/);
      const bridge=await captionY('桥断路器'),incoming=await captionY('1 号进线');
      assert(kind==='innerBridge'?bridge>incoming:bridge<incoming);
      await shot(kind);
      await click('修改方案');
    }
    assert.equal(receipts.size,0);
    assert(!directory.primaryWiring);
    await template.selectOption('double');
    await click('预览接线与版本');
    await ready(/17 台设备.*14 个节点.*32 条引线/);
    await shot('double');
    await save('joint-v1');
    const before=scene,original=directory;
    const [v1]=directory.primaryWiring.schemes;
    assert.equal(v1.version,1);
    assert.equal(v1.templateId,'double');
    assert.equal(buses(scene).length,2);
    assert.notEqual(buses(scene)[0].y,buses(scene)[1].y);
    for (const n of [1,2]) {
      assert.equal(member('T'+n).kind,'threeWindingTransformer');
      assert.equal(member('ES'+n).kind,'earthingSwitch');
      assert.equal(member('PT'+n).kind,'voltageTransformer');
      assert.equal(member('FU'+n).kind,'fuse');
    }
    const pins=id=>directory.primaryWiring.devices.find(d=>d.equipmentId===id).terminals.map(t=>t.nodeId);
    for (const n of [101,102]) {
      assert.equal(pins('QS'+n)[1],pins('QS'+n+'B')[1]);
      assert.notEqual(pins('QS'+n)[0],pins('QS'+n+'B')[0]);
      assert.equal(pins('QF'+n)[0],pins('QS'+n)[1]);
      assert(!member('QS'+n+'L'));
    }
    await open();
    await label('升级 101 回').check();
    assert(!await label('升级 102 回').isChecked());
    await ready('已选 18 / 18 台');
    await shot('upgrade');
    await click('预览接线与版本');
    await ready(/18 台设备.*15 个节点.*34 条引线/);
    await ready(/101 回.*v1.*v2/);
    await shot('diff');
    await dialog.locator('button.sc-primary-change').filter({hasText:'QS101L'}).click();
    assert.equal(await label('标准图缩放').inputValue(),'3');
    await shot('detail');
    await save('joint-v2');
    assert.equal(receipts.size,2);
    const [v2]=directory.primaryWiring.schemes;
    assert.equal(directory.primaryWiring.schemes.length,1);
    assert.equal(v2.instanceId,v1.instanceId);
    assert.equal(v2.version,2);
    assert.deepEqual(v2.bays.filter(b=>b.version===2).map(b=>b.name),['101']);
    assert.deepEqual(v2.bays.find(b=>b.name==='102'),v1.bays.find(b=>b.name==='102'));
    assert.equal(member('QS101L').kind,'disconnector');
    assert(!member('QS102L'));
    assert.equal(pins('QF101')[1],pins('QS101L')[0]);
    for (const device of original.primaryWiring.devices) {
      assert.deepEqual(directory.primaryWiring.devices.find(d=>d.equipmentId===device.equipmentId),device);
      assert.equal(member(device.equipmentId).id,member(device.equipmentId,before).id);
    }
    await rollback();
    assert.deepEqual(scene,before);
    assert.deepEqual(directory,original);
    assert.equal(receipts.size,3);
    await open();
    assert(await label('升级 101 回').isEnabled());
    assert(!await label('升级 101 回').isChecked());
    await shot('restored');
    await click('预览接线与版本');
    await ready('本次未产生变化，无需再次应用。');
    await click('修改方案');
    await label('方案名称').fill('一期双母线');
    await click('预览接线与版本');
    await ready('1 项方案差异');
    await save('renamed');
    assert.deepEqual(scene,before);
    assert.equal(directory.primaryWiring.schemes[0].name,'一期双母线');
    await open();
    await label('解除方案关联').check();
    await click('预览接线与版本');
    await ready('原图内容保持不变');
    await save('detached');
    assert.deepEqual(scene,before);
    assert.deepEqual(directory.primaryWiring,{...original.primaryWiring,schemes:[]});
    await rollback();
    assert.equal(directory.primaryWiring.schemes[0].name,'一期双母线');
    assert.deepEqual(errors,[]);
    console.log('内桥与外桥预览、双母线主变/PT/接地、v1 联合保存、单回升级 v2、改名、解除关联与回滚读回通过');
  }
  function splitBatch(operationId,screens,update) {
    const {rollbackOf}=update;
    if (rollbackOf) {
      assert.deepEqual(screens,[]);
      assert(!update.createScreens && !update.directory);
      assert.equal(receipts.get(rollbackOf)?.createdScreens,true);
      assert.deepEqual([...created.keys()],receipts.get(rollbackOf).screens.map(s=>s.screenId));
      directory=snapshots.get(rollbackOf).directory;
    } else {
      assert.equal(update.createScreens,true);
      assert.equal(screens.length,3);
      assert.equal(created.size,0);
      assert.deepEqual(validateDirectory(update.directory),[]);
      assert.deepEqual(update.directory.equipment,directory.equipment);
      assert.deepEqual(update.directory.primaryWiring.schemes.filter(s=>s.stationId==='source'),directory.primaryWiring.schemes);
      validateSplitSheets(screens);
      for (const {scene,expectedScreenRowVersion} of screens) {
        assert.equal(expectedScreenRowVersion,'0');
        assert.notEqual(scene.screenId,screenId);
        assert.equal(scene.projectId,projectId);
        assert(!created.has(scene.screenId));
        assert(!primaryIssues(scene,update.directory).some(i=>i.severity==='error'));
        created.set(scene.screenId,scene);
      }
      snapshots.set(operationId,{directory});
      directory=update.directory;
    }
    const rows=[...created.keys()].map(screenId=>({screenId,rowVersion:rollbackOf?'0':'1'}));
    if (rollbackOf) created.clear();
    revision+=1+rows.length;
    dirVersion++;
    const receipt={...version(),operationId,screens:rows,directoryRowVersion:String(dirVersion),
      createdScreens:true,...(rollbackOf?{rollbackOf}:{})};
    receipts.set(operationId,receipt);
    return receipt;
  }
  async function stationFlow() {
    const {stationTemplate}=await import('../../web/features/screens/station-template.mjs');
    const initial=structuredClone(directory);
    const matchEight=async capture=>{
      await click('跨站测点匹配');
      await ready(/已选用 0 \/ 8/);
      await click('采纳唯一匹配（4）');
      await label('批量分合极性').selectOption('normal');
      await click('确认位置（4）');
      await ready(/已选用 8 \/ 8/);
      if (capture) await shot('points');
      await click('预览量测布置');
      await label('确认整站新建').waitFor();
      await ready('已配 8 个点');
    };
    assert.equal(await label('成图方式').inputValue(),'split');
    const [file]=await Promise.all([page.waitForEvent('download'),click('导出站型模板')]);
    const json=fs.readFileSync(await file.path());
    assert.deepEqual(JSON.parse(json),stationTemplate(initial,'source'));
    assert.doesNotMatch(json.toString(),/source-|青溪站|原站双母线|equipmentId|slotId|pointId|stationId/);
    await click('生成拆图预览');
    await ready(/2 张新图.*2 对跨图接线/);
    await shot('local');
    await click('站型与范围');
    await label('成图方式').selectOption('file');
    await label('目标站').selectOption('target');
    const upload=buffer=>label('导入站型模板').setInputFiles({name:file.suggestedFilename(),mimeType:'application/json',buffer});
    await upload(Buffer.from(JSON.stringify({...JSON.parse(json),stationId:'source'})));
    await ready('请选择 v1 站型模板');
    assert(await button('核对目标设备').isDisabled());
    await upload(json);
    await ready('4 回出线');
    await shot('import');
    await click('核对目标设备');
    await click('生成拆图预览');
    await matchEight(false);
    await label('确认整站新建').check();
    revoked=true;
    await click('联合新建图模');
    await ready(/已选测点的授权/);
    assert.equal(receipts.size,0);
    assert.deepEqual(directory,initial);
    revoked=false;
    await open();
    await label('成图方式').selectOption('reuse');
    await label('目标站').selectOption('target');
    await label('每图出线回数').fill('2');
    await shot('parameters');
    await click('核对目标设备');
    await button('生成拆图预览').waitFor();
    const breaker=label('双母线方案 1 101 回 断路器');
    assert.equal(await breaker.inputValue(),'target-QF101');
    assert(!(await breaker.locator('option').evaluateAll(rows=>rows.some(r=>r.value.startsWith('source-')))));
    await breaker.selectOption('target-QF102');
    await ready('目标设备重复占用');
    assert(await button('生成拆图预览').isDisabled());
    await breaker.selectOption('target-QF101');
    await shot('devices');
    await click('生成拆图预览');
    await button('跨站测点匹配').waitFor();
    await ready('模板需求 8 项');
    await shot('overview');
    const canvas=dialog.locator('.sc-primary-canvas');
    await canvas.locator('[data-element-kind="terminal"][role="button"]').first().click();
    await canvas.locator('strong').filter({hasText:/回/}).waitFor();
    await canvas.getByRole('button',{name:/01.*全站总览.*打开关联画面/}).click();
    await canvas.locator('strong').filter({hasText:/主接线/}).waitFor();
    await click('端口对 4');
    assert.equal(await dialog.locator('.sc-book-link').count(),4);
    await dialog.locator('.sc-book-link').first().getByRole('button').last().click();
    await dialog.locator('.sc-primary-canvas strong').filter({hasText:/回/}).waitFor();
    await shot('links');
    await matchEight(true);
    await click('量测 8');
    await dialog.locator('.sc-primary-change').filter({hasText:'target-QF101-current'}).first().click();
    assert(await button('联合新建图模').isDisabled());
    assert.equal(receipts.size,0);
    assert.deepEqual(directory,initial);
    await label('确认整站新建').check();
    await shot('review');
    await click('联合新建图模');
    await dialog.waitFor({state:'hidden'});
    assert.equal(receipts.size,1);
    assert.equal(created.size,3);
    assert.deepEqual(readback,new Set(created.keys()));
    const sheets=[...created.values()];
    assert.equal(await label('选择画面').inputValue(),sheets[0].screenId);
    assert.deepEqual(sheets.map(s=>ports(s).length),[4,2,2]);
    assert.deepEqual(stationTemplate(directory,'target'),stationTemplate(initial,'source'));
    assert.doesNotMatch(JSON.stringify(sheets),/source-|青溪站|原站双母线/);
    const equipment=new Map(directory.equipment.filter(d=>d.stationId==='target').map(d=>[d.equipmentId,d]));
    const ids=directory.primaryWiring.schemes.filter(s=>s.stationId==='target')
      .flatMap(s=>s.bays.flatMap(b=>b.devices.map(d=>d.equipmentId)));
    const all=sheets.flatMap(s=>s.elements);
    assert.ok(ids.length>0);
    assert.deepEqual(all.filter(e=>e.primaryRef?.role==='device').map(e=>e.equipmentId).sort(),ids.sort());
    assert(all.every(e=>!e.equipmentId || equipment.has(e.equipmentId)));
    assert(!all.some(e=>e.electrical?.role==='source'));
    const selected=all.filter(e=>e.binding);
    assert.equal(selected.length,8);
    for (const e of selected) {
      const slot=equipment.get(e.equipmentId).pointBindings.find(b=>b.slotId===e.bindingSlot.key);
      assert.equal(e.binding.pointId,slot.pointId);
      assert(points.get(slot.pointId).nodes.includes(e.binding.nodeId));
    }
    await shot('saved');
    await label('选择画面').selectOption(sheets[1].screenId);
    await page.locator('.sc-canvas svg.sc-scene [data-element-kind="value"]').first().waitFor();
    await shot('feeders');
    await rollback();
    assert.equal(receipts.size,2);
    assert.equal(created.size,0);
    assert.deepEqual(directory,initial);
    assert.deepEqual(scene,blank);
    if (emptyStation) {
      await page.locator('.sc-first-screen').waitFor();
      assert.equal(await label('选择画面').count(),0);
      assert(await button('整站拆图与复用').isEnabled());
      await page.reload();
      await page.locator('.sc-first-screen').waitFor();
    } else {
      assert.deepEqual(await label('选择画面').locator('option').evaluateAll(rows=>rows.map(row=>row.value).filter(Boolean)),[screenId]);
    }
    assert.deepEqual(errors,[]);
    await shot('restored');
    console.log('本站拆图、站型文件往返、撤权保护、双母线跨站复用、8 项配点、3 张图和 4 对端口、读回及联合回滚通过');
  }
  try {
    await page.route('**/api/**',async route=>{
      const req=route.request(),url=new URL(req.url()),p=url.pathname;
      const reply=data=>route.fulfill({json:{...version(),...data}});
      if (p==='/api/v1/screens/batch') {
        if(req.method()==='GET') return route.fulfill({json:receipts.get(url.searchParams.get('operationId'))});
        const {expectedRevisionRowVersion,screens,wiringUpdate,operationId}=req.postDataJSON();
        assert.equal(expectedRevisionRowVersion,String(revision));
        assert.equal(wiringUpdate.expectedDirectoryRowVersion,String(dirVersion));
        assert(!receipts.has(operationId));
        if (split) return route.fulfill({json:splitBatch(operationId,screens,wiringUpdate)});
        const rollbackOf=wiringUpdate.rollbackOf;
        if (rollbackOf) {
          assert.deepEqual(screens,[]);
          ({directory,scene}=snapshots.get(rollbackOf));
        } else {
          assert.equal(screens.length,1);
          assert.equal(screens[0].expectedScreenRowVersion,String(rowVersion));
          snapshots.set(operationId,{directory,scene});
          directory=wiringUpdate.directory;
          scene=screens[0].scene;
        }
        assert.deepEqual(validateDirectory(directory),[]);
        assert.deepEqual(validateScene(scene),[]);
        assert(!primaryIssues(scene,directory).some(i=>i.severity==='error'));
        revision+=2;rowVersion++;dirVersion++;
        const receipt={...version(),operationId,screens:[row()],directoryRowVersion:String(dirVersion),...(rollbackOf?{rollbackOf}:{})};
        receipts.set(operationId,receipt);
        return route.fulfill({json:receipt});
      }
      assert.equal(req.method(),'GET');
      if(p==='/api/v1/equipment/draft')return reply({directory,rowVersion:String(dirVersion)});
      if(p==='/api/v1/screens/points'){
        const q=url.searchParams.get('search') || '';
        const lost=split?'target-QF101-current':'qx-101-power';
        const hits=[...points.values()].filter(pt=>pt.pointId.includes(q) && (!revoked || pt.pointId!==lost));
        hits.sort((a,b)=>a.pointId<b.pointId?-1:1);
        return reply({points:hits,nextAfterPointId:null});
      }
      assert.equal(p,'/api/v1/screens/draft');
      if(url.searchParams.has('screenId')){
        const id=url.searchParams.get('screenId');
        if(!emptyStation && id===screenId)return reply({scene,rowVersion:String(rowVersion)});
        assert(created.has(id));
        readback.add(id);
        return reply({scene:created.get(id),rowVersion:'1'});
      }
      const extra=[...created.values()].map(({screenId,name})=>({screenId,name,rowVersion:'1'}));
      const existing=emptyStation?[]:[{...row(),name:scene.name}];
      return reply({screens:[...existing,...extra],...(url.searchParams.get('requireComplete')==='true'?{complete:true}:{})});
    });
    await open();
    if (split) {
      await stationFlow();
      return;
    }
    if (versions) {
      await versionFlow();
      return;
    }
    assert.equal(await label('接线来源').inputValue(),'build');
    assert.equal(await label('接线方式').inputValue(),'2');
    await shot('parameters');
    await label('接线方式').selectOption('1');
    await label('Ⅰ段出线回数').fill('4');
    await label('Ⅰ段预留列数').fill('1');
    await click('核对间隔设备');
    await ready('已选设备 9 / 9');
    await click('生成接线预览');
    await ready(/9 台设备.*10 个节点.*18 条引线/);
    await shot('single');
    await click('取消');
    await click('按标准方案成图');
    assert.equal(receipts.size,0);
    assert(!directory.primaryWiring);
    assert.equal(scene.elements.length,0);
    await click('核对间隔设备');
    await ready('已选设备 27 / 27');
    await shot('match');
    await dialog.getByRole('button',{name:/方案参数/}).click();
    assert(await label('出线起始编号').isEnabled());
    await label('Ⅰ段出线回数').fill('5');
    await click('核对间隔设备');
    assert.equal(await label('Ⅱ段出线 1断路器').inputValue(),'QF106');
    await dialog.getByRole('button',{name:/方案参数/}).click();
    await label('Ⅰ段出线回数').fill('6');
    await click('核对间隔设备');
    await ready('已选设备 27 / 27');
    const first=label('Ⅰ段出线 1断路器');
    await first.selectOption('QF102');
    await ready(/重复选择/);
    assert(await button('生成接线预览').isDisabled());
    await first.selectOption('QF101');
    await click('生成接线预览');
    await ready(/27 台设备.*28 个节点.*54 条引线/);
    assert.equal(receipts.size,0);
    await shot('preview');
    await click('原图');
    await ready('原图为空白画面。');
    await click('标准图');
    if (measured) {
      await match(true);
      await label('确认标准成图').check();
      revoked=true;
      await click('进入全站联合预览');
      await ready(/已选测点的授权/);
      assert.equal(receipts.size,0);
      await click('取消');
      revoked=false;
      await click('智能测点匹配');
      await ready(/已选用 36 \/ 36/);
      await click('预览量测布置');
    }
    await save();
    assert.equal(scene.elements.length,measured?212:164);
    if (measured) checkMeasure(12);
    assert.equal(buses(scene).length,2);
    assert.equal(buses(scene)[0].y,buses(scene)[1].y);
    for(let n=101;n<=112;n++)assert.equal(cx(member('QS'+n)),cx(member('QF'+n)));
    const before=scene,original=directory;
    await open();
    assert.equal(await label('接线来源').inputValue(),'existing');
    await click('核对间隔设备');
    await click('生成接线预览');
    await ready(/无需再次应用/);
    if (measured) {
      await click('智能测点匹配');
      await ready(/已选用 0 \/ 36.*已保留 36/);
      await click('返回接线预览');
      assert(await button('应用到编辑区').isDisabled());
    }
    await label('接线来源').selectOption('build');
    await label('Ⅱ段出线回数').fill('');
    await label('Ⅱ段出线回数').press('7');
    await click('核对间隔设备');
    await ready('已选设备 29 / 29');
    await click('生成接线预览');
    await ready(/29 台设备.*30 个节点.*58 条引线/);
    await dialog.getByRole('button',{name:/^图面变化/}).click();
    await shot('expansion');
    await dialog.locator('.sc-primary-change').filter({hasText:'113 隔离'}).first().click();
    assert.equal(await label('标准图缩放').inputValue(),'3');
    await shot('detail');
    const paper=dialog.locator('.sc-primary-paper');
    assert(await paper.evaluate(box=>box.scrollLeft>0 && box.scrollTop>0));
    if (measured) await match(false);
    await save();
    assert.equal(cx(member('QS113')),cx(member('QF113')));
    assert(cx(member('QS113'))>cx(member('QS112')));
    for(const e of before.elements.filter(e=>e.primaryRef?.role==='device'))
      assert.deepEqual(member(e.equipmentId),e);
    assert.equal(scene.elements.length,measured?228:176);
    if (measured) checkMeasure(13);
    assert.equal(receipts.size,2);
    await rollback();
    assert.deepEqual(scene,before);assert.deepEqual(directory,original);

    await open();
    await label('标准图更新方式').selectOption('local');
    await click('核对间隔设备');
    assert(await button('生成接线预览').isDisabled());
    await label('重排 101 回').check();
    await click('生成接线预览');
    await ready(/无需再次应用/);
    await click('取消');

    if (measured) {
      await open();
      await click('核对间隔设备');
      await click('生成接线预览');
      await click('智能测点匹配');
      await label('显示项目 无功').check();
      await label('显示项目 电压').check();
      await click('采纳唯一匹配（2）');
      await click('预览量测布置');
      await ready(/位置 \+0.*量测 \+2/);
      await label('确认标准成图').check();
      revoked=true;
      points.get('qx-101-voltage').nodes.push('west');
      await click('应用到编辑区');
      await ready(/已选测点的授权/);
      assert.equal(receipts.size,3);
      points.get('qx-101-voltage').nodes.pop();
      revoked=false;
      await label('确认标准成图').check();
      await click('应用到编辑区');
      await dialog.waitFor({state:'hidden'});
      await click('撤销');
      assert(await button('保存草稿').isDisabled());
      await click('重做');
      assert(await button('保存草稿').isEnabled());
      assert.deepEqual(errors,[]);
      console.log('标准成图测点 36→39、枚举分合、来源、撤权、量测增量、联合读回与回滚、额外量测和撤销重做通过');
      return;
    }
    // A legacy generic layout must be convertible without writing the catalogue.
    scene=planPrimaryUpdate(blank,directory,stationId).scene;
    assert.notEqual(buses(scene)[0].y,buses(scene)[1].y);
    revision++;rowVersion++;
    await open();
    await label('标准图更新方式').selectOption('reflow');
    await click('核对间隔设备');
    await click('生成接线预览');
    await label('确认标准成图').check();
    revision++;
    await click('应用到编辑区');
    await ready(/设备目录与画面草稿版本不一致/);
    assert(await button('应用到编辑区').isDisabled());
    await open();
    await label('标准图更新方式').selectOption('reflow');
    await click('核对间隔设备');
    await click('生成接线预览');
    await label('确认标准成图').check();
    await click('应用到编辑区');
    await dialog.waitFor({state:'hidden'});
    assert(await button('保存草稿').isEnabled());
    await click('撤销');
    assert(await button('保存草稿').isDisabled());
    await click('重做');
    assert(await button('保存草稿').isEnabled());
    assert.equal(receipts.size,3);
    assert.deepEqual(errors,[]);
    console.log('单母线预览取消、分段自动接线、联合读回、13 回扩建、幂等、联合回滚、局部对齐、版本冲突与通用图重排撤销通过');
  } catch(e) {
    console.error(e.message,errors,(await dialog.innerText({timeout:1000}).catch(()=>'' )).slice(-800));
    await shot('failure');
    throw e;
  } finally {await browser.close();}
})().catch(e=>{console.error(e.message);process.exitCode=1;});
