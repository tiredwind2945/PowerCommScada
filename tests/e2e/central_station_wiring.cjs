'use strict';
const fs=require('node:fs');
const assert=require('node:assert/strict');
const path=require('node:path');
const {chromium}=require('playwright');
const origin=process.env.TEST_ORIGIN || 'http://127.0.0.1:5191';
const output=process.env.STATION_SCREENSHOTS;
const projectId='collector-ui',revisionId='draft',stationId='station-1';

(async()=>{
  const {createScene,createElement,validateScene}=await import('../../web/features/screens/model.mjs');
  const {planPrimaryUpdate}=await import('../../web/features/screens/primary-update.mjs');
  const {primaryIssues}=await import('../../web/features/screens/primary-references.mjs');
  let directory=structuredClone(require('../../contracts/equipment/v1/primary-wiring.example.json'));
  directory.projectId=projectId;directory.stations[0].name='东岭变电站';
  const w=directory.primaryWiring;
  w.nodes[0].name='进线母线';w.nodes[1].name='Ⅰ段母线';w.nodes[2].name='城北分支';
  for(const e of directory.equipment)e.configurationStatus='ready';
  directory.equipment[1].name='城北线断路器';directory.equipment[2].name='城北泵站';
  for(const [i,name] of [[2,'东郊'],[3,'南园']]) {
    const nodeId='out'+i;
    w.nodes.push({...w.nodes[2],name:name+'分支',nodeId});
    for (const [k,label] of [[1,name+'线断路器'],[2,name+'泵站']]) {
      const device=structuredClone(w.devices[k]),equipmentId=(k===1?'qf':'m')+i;
      directory.equipment.push({...directory.equipment[k],equipmentId,name:label,code:equipmentId});
      device.equipmentId=equipmentId;device.terminals.at(-1).nodeId=nodeId;
      w.devices.push(device);
    }
  }
  w.nodes.push({...w.nodes[1],nodeId:'second',name:'Ⅱ段母线'});
  const main=planPrimaryUpdate({...createScene(projectId,'main','东岭站一次接线图'),width:760,height:660},directory,stationId).scene;
  const other={...structuredClone(main),screenId:'other',name:'10 kV 配电分图'};
  const peer=createScene(projectId,'peer','站用电分图');
  for(const [here,there] of [[main,peer],[peer,main]])
    here.elements.push({...createElement('junction',702,545),id:'port',linkScreenId:there.screenId,
      electrical:{role:'port',peerId:'port',terminal:1,voltageV:10000}});
  const overview=createScene(projectId,'overview','全站运行总览');
  overview.elements.push({...createElement('rectangle',20,25),linkScreenId:'main',panel:{type:'embed'}});
  const scenes=new Map([main,other,peer,overview].map(scene=>[scene.screenId,scene]));
  for(const scene of scenes.values())assert.deepEqual(validateScene(scene),[]);
  const rows=new Map([...scenes.keys()].map(id=>[id,1]));
  let revision=5,directoryRow=2,complete=true,posts=0;
  const receipts=new Map(), originals=new Map();
  const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_BIN || '/usr/bin/google-chrome'});
  const page=await browser.newPage({viewport:{width:1920,height:1080}});
  page.setDefaultTimeout(7000);
  const errors=[];
  page.on('pageerror',e=>errors.push(e.message));
  const dialog=page.getByRole('dialog');
  const button=name=>page.getByRole('button',{name,exact:true});
  const label=name=>page.getByLabel(name,{exact:true});
  const click=name=>button(name).click();
  async function shot(name) {
    if (!output)return;
    await page.mouse.move(2,2);
    await page.screenshot({path:path.join(output,'station-'+name+'.png'),animations:'disabled'});
  }
  function record(name) {
    if(!output)return;
    for(const [id,scene] of scenes)fs.writeFileSync(path.join(output,name+'-'+id+'.json'),JSON.stringify(scene));
    fs.writeFileSync(path.join(output,name+'-directory.json'),JSON.stringify(directory));
  }
  const packet=fields=>({schemaVersion:1,projectId,revisionId,revisionRowVersion:String(revision),...fields});
  const summary=id=>({screenId:id,rowVersion:String(rows.get(id))});
  try {
    await page.route('**/api/**',route=>{
      const req=route.request(),url=new URL(req.url()),p=url.pathname;
      const reply=data=>route.fulfill({json:packet(data)});
      if (p==='/api/v1/screens/batch') {
        if(req.method()==='GET') return route.fulfill({json:receipts.get(url.searchParams.get('operationId'))});
        const {screens,operationId,wiringUpdate,expectedRevisionRowVersion}=req.postDataJSON();
        assert.equal(expectedRevisionRowVersion,String(revision));
        assert(!receipts.has(operationId));posts++;
        const rollback=wiringUpdate?.rollbackOf;
        let next=screens.map(r=>r.scene);
        for (const item of screens) assert.equal(item.expectedScreenRowVersion,String(rows.get(item.scene.screenId)));
        if(wiringUpdate) {
          assert.equal(wiringUpdate.expectedDirectoryRowVersion,String(directoryRow));
          if(rollback){
            assert.deepEqual(screens,[]);
            ({directory,next}=structuredClone(originals.get(rollback)));
          } else {
            originals.set(operationId,structuredClone({directory,next:next.map(s=>scenes.get(s.screenId))}));
            directory=wiringUpdate.directory;
          }
          directoryRow++;revision++;
        }
        for (const doc of next) {
          assert.deepEqual(validateScene(doc),[]);
          scenes.set(doc.screenId,doc);revision++;rows.set(doc.screenId,rows.get(doc.screenId)+1);
        }
        for(const s of scenes.values())assert(!primaryIssues(s,directory).some(i=>i.severity==='error'));
        const receipt=packet({operationId,screens:next.map(s=>summary(s.screenId)),
          ...(wiringUpdate?{directoryRowVersion:String(directoryRow)}:{}),...(rollback?{rollbackOf:rollback}:{})});
        receipts.set(operationId,receipt);
        return route.fulfill({json:receipt});
      }
      assert.equal(req.method(),'GET');
      if(p==='/api/v1/equipment/draft')return reply({directory,rowVersion:String(directoryRow)});
      if(p==='/api/v1/screens/points')return reply({points:[],nextAfterPointId:null});
      assert.equal(p,'/api/v1/screens/draft');
      const id=url.searchParams.get('screenId');
      if(id)return reply({scene:scenes.get(id),rowVersion:String(rows.get(id))});
      return reply({screens:[...scenes].map(([k,s])=>({...summary(k),name:s.name})),
        ...(url.searchParams.get('requireComplete')==='true' && complete?{complete:true}:{})});
    });
    async function open() {
      await page.goto(origin+'/tests/collector-editor.html?business=central',{timeout:30000});
      await label('选择画面').selectOption('main');
      await page.locator('.sc-canvas svg.sc-scene').waitFor();
    }
    const original=structuredClone(directory);
    await open();
    await click('全站校验');
    await dialog.getByText(/接线一致 11 \/ 11/).waitFor();
    await shot('audit');
    await click('取消');
    await click('一次接线模型');
    await label('接入节点 qf2 T1').selectOption('second');
    await click('全站联合预览');
    await dialog.getByText(/影响范围 · 4 张/).waitFor();
    await dialog.getByText('跨图端口',{exact:true}).waitFor();
    await dialog.getByText('嵌入父图',{exact:true}).waitFor();
    await shot('impact');
    await click('预览批量同步');
    const include=label('同步 10 kV 配电分图');
    assert(await include.isChecked());
    await include.uncheck();
    assert(await button('联合保存图模').isDisabled());
    await dialog.getByText(/仍有失效的一次接线引用/).waitFor();
    await shot('blocked');
    await include.check();
    await click('保存前');await click('同步后');
    await label('确认批量同步').check();
    await shot('batch');
    await click('联合保存图模');
    await dialog.waitFor({state:'hidden'});
    assert.equal(posts,1);
    assert.equal(rows.get('main'),2);assert.equal(rows.get('other'),2);
    assert.equal(rows.get('peer'),1);assert.equal(rows.get('overview'),1);
    assert.equal(directory.primaryWiring.devices.find(d=>d.equipmentId==='qf2').terminals[0].nodeId,'second');
    record('joint');
    await open();
    await click('全站校验');
    await click('联合回滚');
    assert.equal(await label('原联合操作号').inputValue(),[...receipts.keys()][0]);
    await click('核查联合批次');
    await label('确认联合回滚').check();
    await shot('rollback');
    await click('回滚联合批次');
    await dialog.waitFor({state:'hidden'});
    assert.deepEqual(directory,original);assert.deepEqual(scenes.get('main'),main);
    assert.deepEqual(scenes.get('other'),other);assert.equal(rows.get('main'),3);assert.equal(revision,11);
    record('restored');
    directory.primaryWiring.devices.find(d=>d.equipmentId==='qf2').terminals[0].nodeId='second';
    revision++;directoryRow++;
    await open();
    await click('全站校验');
    await dialog.getByText(/错误 2/).waitFor();
    await shot('mismatch');
    await click('批量同步');
    await label('确认批量同步').check();
    await click('批量保存画面');
    await dialog.waitFor({state:'hidden'});
    assert.equal(posts,3);assert.equal(directoryRow,5);
    assert.equal(rows.get('main'),4);assert.equal(rows.get('other'),4);
    complete=false;
    await click('全站校验');
    await dialog.getByText(/无法确认画面列表完整/).waitFor();
    assert(await button('查看变更影响').isDisabled());
    assert.deepEqual(errors,[]);
    console.log('全站校验、跨图与嵌入影响、漏选拦截、两图联合保存、重开回滚、批量修复与不完整列表拦截通过');
  } catch (error) {
    console.error(error.message,errors,(await dialog.innerText({timeout:1000}).catch(()=>'' )).slice(-800));
    await shot('failure');throw error;
  } finally {await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
