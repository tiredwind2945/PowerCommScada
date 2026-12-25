'use strict';
// Real desktop editor, two linked draft drawings, no publication or field services.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const {chromium}=require('playwright');
const origin=process.env.TEST_ORIGIN || 'http://127.0.0.1:5191';
const output=process.env.POWER_SCREENSHOTS;
const projectId='collector-ui',revisionId='draft',stationId='station-1';

async function fixture(){
  const {createScene,createElement,validateScene}=await import('../../web/features/screens/model.mjs');
  const {validateDirectory}=await import('../../web/features/equipment/model.mjs');
  const {connectPorts}=await import('../../web/features/screens/wiring.mjs');
  const {primaryIssues}=await import('../../web/features/screens/primary-references.mjs');
  const {reciprocal}=await import('../../web/features/screens/electrical-model.mjs');
  const wiring={schemaVersion:1,nodes:[],devices:[]};
  const directory={schemaVersion:1,projectId,primaryWiring:wiring,equipment:[],areas:[],
    stations:[{stationId,name:'青溪变电站',code:'QX',description:''}]};
  const make=(id,name)=>({...createScene(projectId,id,name),width:760,height:660});
  const main=make('main','青溪站主接线'),other=make('other','东郊备用进线');
  const scenes=new Map([main,other].map(s=>[s.screenId,s]));
  const add=(scene,id,kind,x,y,fields)=>{
    const e={...createElement(kind,x,y),id,layer:1,stroke:'#294b72',...fields};
    scene.elements.push(e);
    return e;
  };
  const ref=(role,extra)=>({schemaVersion:1,role,...extra});
  function bus(scene,nodeId,name,voltageV,x,y,width,role='node'){
    wiring.nodes.push({nodeId,stationId,name,kind:'busbar',voltageV});
    const e=add(scene,nodeId,'busbar',x,y-4,{width,primaryRef:ref('node',{nodeId}),
      electrical:{role,terminal:0,voltageV,...(role==='source'?{threshold:voltageV/2}:{})}});
    add(scene,nodeId+'-caption','text',x+(role==='source'?85:0),y-41,{text:name,width:232,
      primaryRef:ref('nodeLabel',{nodeId,baseText:name})});
    return e;
  }
  function device(scene,equipmentId,name,kind,x,y,nodes){
    const equipment={equipmentId,stationId,areaId:'',category:kind,code:equipmentId,name,description:'',
      configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots:[],pointBindings:[]};
    directory.equipment.push(equipment);
    const e=add(scene,equipmentId,kind,x,y,{equipmentId,primaryRef:ref('device')});
    e.x-=e.width/2;e.y-=e.height/2;
    const bottom=nodes.length===1;
    add(scene,equipmentId+'-caption','text',bottom?x-46:e.x+e.width+18,bottom?e.y+e.height+6:y-16,
      {equipmentId,text:name,width:156,primaryRef:ref('deviceLabel',{baseText:name})});
    const terminals=nodes.map((node,i)=>{
      const number=i+1,terminalId='pin'+number,nodeId=node.id;
      const path=connectPorts(e,number,node,(x-node.x)/node.width);
      add(scene,equipmentId+'-'+terminalId,'wire',path.x,path.y,{...path,layer:0,equipmentId,
        primaryRef:ref('lead',{nodeId,terminalId})});
      return {number,name:'端子 '+number,nodeId,terminalId};
    });
    wiring.devices.push({equipmentId,kind,terminals});
  }
  const high=bus(main,'source','城北主电源',110000,90,56,480,'source');
  const low=bus(main,'section','10 kV Ⅰ段母线',10000,90,254,480);
  const load=bus(main,'tie','联络母线',10000,90,445,575);
  device(main,'t1','1 号主变','transformer',345,150,[high,low]);
  device(main,'qf1','101 主进线','breaker',345,345,[low,load]);
  device(main,'pump','泵站电机','motor',155,545,[load]);
  device(main,'fan','风机电机','motor',380,545,[load]);
  device(main,'earth','接地开关','earthingSwitch',603,545,[load]);
  const reserve=bus(other,'backup','东郊备用电源',10000,95,130,540,'source');
  const receiving=bus(other,'receiving','联络端口',10000,95,500,540);
  device(other,'qf2','102 备用进线','breaker',365,310,[reserve,receiving]);
  for(const [e,peer,sheet] of [[load,receiving,other],[receiving,load,main]]){
    e.electrical={...e.electrical,role:'port',peerId:peer.id};
    e.linkScreenId=sheet.screenId;
  }
  assert(reciprocal(main,load,other));
  assert.deepEqual(validateDirectory(directory),[]);
  for(const scene of scenes.values()){
    assert.deepEqual(validateScene(scene),[]);
    assert.deepEqual(primaryIssues(scene,directory),[]);
  }
  return {directory,scenes};
}

async function exercise(){
  const {directory,scenes}=await fixture();
  const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_BIN||'/usr/bin/google-chrome'});
  const page=await browser.newPage({viewport:{width:1920,height:1080}});
  page.setDefaultTimeout(8000);
  const errors=[],writes=[],reads=new Set();
  page.on('pageerror',e=>errors.push(e.message));
  await page.routeWebSocket('**/api/**',socket=>{
    errors.push('分析不应建立运行订阅');
    socket.close();
  });
  const dialog=page.getByRole('dialog',{name:'全站电气分析'});
  const button=name=>page.getByRole('button',{name,exact:true});
  const click=name=>button(name).click();
  const label=name=>page.getByLabel(name,{exact:true});
  const control=(mode,name)=>dialog.locator('select[aria-label^="'+mode+' "][aria-label*="'+name+'"]');
  const base=(name,state)=>control('基准',name).selectOption(state);
  const change=(name,state)=>control('模拟',name).selectOption(state);
  const result=(type,content)=>dialog.locator('.sc-power-'+type).filter({hasText:content}).first();
  const energy=(id,state)=>dialog.locator('[data-element-id="'+id+'"] [data-energy="'+state+'"]').first().waitFor();
  async function shot(name){
    if(!output)return;
    fs.mkdirSync(output,{recursive:true});
    await page.mouse.move(2,2);
    await page.screenshot({path:path.join(output,'power-'+name+'.png'),animations:'disabled'});
  }
  let complete=true,stale=false;
  try{
    await page.route('**/api/**',route=>{
      const request=route.request(),url=new URL(request.url());
      const {pathname,searchParams:q}=url;
      if(request.method()!=='GET'){
        writes.push([request.method(),pathname]);
        return route.abort();
      }
      const reply=data=>route.fulfill({json:{schemaVersion:1,projectId,revisionId,revisionRowVersion:'7',...data}});
      if(pathname==='/api/v1/equipment/draft')return reply({directory,rowVersion:'3'});
      if(pathname==='/api/v1/screens/points')return reply({points:[],nextAfterPointId:null});
      if(pathname!=='/api/v1/screens/draft'){
        errors.push('非预期读取 '+pathname);
        return route.abort();
      }
      const id=q.get('screenId');
      if(id){reads.add(id);return reply({scene:scenes.get(id),rowVersion:stale&&id==='other'?'4':'2'});}
      return reply({screens:[...scenes.values()].map(({screenId,name})=>({screenId,name,rowVersion:'2'})),
        ...(q.get('requireComplete')==='true'?{complete}:{})});
    });
    await page.goto(origin+'/tests/collector-editor.html?business=central',{timeout:30000});
    await label('选择画面').selectOption('main');
    await page.locator('.sc-canvas svg.sc-scene').waitFor();
    await click('全站电气分析');
    await dialog.waitFor();
    // Scenarios below only change in-memory assumptions.
    await control('基准','城北主电源').waitFor();
    assert.deepEqual(reads,new Set(['main','other']));
    assert.equal(await control('基准','101 主进线').inputValue(),'unknown');
    await base('城北主电源','on');
    await base('东郊备用电源','on');
    await base('101 主进线','on');
    await base('102 备用进线','off');
    await base('接地开关','off');
    await shot('base');
    const tracePump=async()=>{
      await click('供电路径');
      await label('追踪对象').selectOption({label:'泵站电机 · 青溪站主接线'});
    };
    await tracePump();
    await result('path','城北主电源').waitFor();
    assert.equal(await result('path','东郊备用电源').count(),0);
    await click('查看该端子的连通范围');
    await dialog.locator('.sc-power-island[aria-pressed="true"]').filter({hasText:/带电区.*分列供电/}).waitFor();
    await click('工况设置');
    await change('101 主进线','off');
    await click('停电影响');
    await result('impact','泵站电机').waitFor();
    await result('impact','风机电机').waitFor();
    await dialog.getByText(/失电 5\s+部分失电 2/).waitFor();
    await energy('pump','dead');
    await click('看基准图');
    await energy('pump','live');
    await click('看模拟图');
    await energy('pump','dead');
    await shot('impact');
    await label('影响类别').selectOption('partial');
    assert.equal(await dialog.locator('.sc-power-impact').count(),2);
    await click('孤岛分析');
    await result('island',/联络母线.*当前无可达供电电源/).waitFor();
    await result('island',/101 主进线.*102 备用进线/).waitFor();
    await shot('island');
    // An uncertain breaker can only establish a possible path.
    await click('工况设置');
    await change('102 备用进线','unknown');
    await tracePump();
    await result('path','可能路径').waitFor();
    await energy('pump','unknown');
    // With only the reserve breaker closed the pump must be supplied across sheets.
    await click('工况设置');
    await change('102 备用进线','on');
    await tracePump();
    await result('path','东郊备用电源').waitFor();
    await result('path','102 备用进线').waitFor();
    await energy('pump','live');
    assert.equal(await result('path','城北主电源').count(),0);
    await shot('path');
    await click('查看该端子的连通范围');
    await dialog.locator('.sc-power-island[aria-pressed=true]').filter({hasText:'东郊备用电源'}).waitFor();
    await dialog.locator('.sc-power-results button').filter({hasText:'泵站电机'}).first().waitFor();
    await click('供电路径');
    await dialog.locator('.sc-power-path button').filter({hasText:'东郊备用电源'}).click();
    assert.equal(await label('分析画面').inputValue(),'other');
    await dialog.locator('[data-element-id="qf2"]').waitFor();
    await label('分析画面').selectOption('main');
    await click('工况设置');
    await change('101 主进线','on');
    await tracePump();
    assert.equal(await label('供电来源').locator('option').count(),2);
    await label('供电来源').selectOption('1');
    await dialog.getByText('2 个可达电源').waitFor();
    // The de-energized source terminal remains connected to another live source.
    await click('工况设置');
    await change('城北主电源','off');
    await click('反送电分析');
    await result('backfeed','城北主电源').waitFor();
    const winding=result('backfeed',/1 号主变.*T2.*10 kV.*T1.*110 kV/);
    await winding.waitFor();
    await shot('backfeed');
    await winding.click();
    await result('path','东郊备用电源').waitFor();
    assert.equal(await label('追踪端子').inputValue(),'1');
    await click('工况设置');
    await change('接地开关','on');
    await click('全站校核');
    await result('finding','接地端与供电电源导通').waitFor();
    await shot('audit');
    await label('校核站点').selectOption(stationId);
    await label('校核级别').selectOption('error');
    assert.equal(await dialog.locator('.sc-power-finding').count(),1);
    await click('清空试算');
    await click('工况设置');
    assert.equal(await control('模拟','101 主进线').inputValue(),'');
    assert.equal(await control('基准','101 主进线').inputValue(),'on');
    await click('结束试算');
    await dialog.waitFor({state:'hidden'});
    assert(await button('保存草稿').isDisabled());
    await click('全站电气分析');
    await control('基准','101 主进线').waitFor();
    assert.equal(await control('基准','101 主进线').inputValue(),'unknown');
    await click('取消');
    // A partial listing or a concurrent edit must never be presented as a full station.
    for(const [kind,pattern] of [['partial',/无法确认画面列表完整/],['stale',/工程草稿已变化/]]){
      complete=kind!=='partial';stale=kind==='stale';
      await click('全站电气分析');
      await dialog.getByText(pattern).waitFor();
      assert.equal(await control('基准','城北主电源').count(),0);
      await click('取消');
    }
    assert.deepEqual(writes,[]);
    assert.deepEqual(errors,[]);
    console.log('全站跨图路径、双电源切换、停电影响、孤岛、反送电、接地校核、试算隔离与草稿一致性检查通过');
  }catch(e){
    console.error(e.message,errors,writes,(await dialog.innerText({timeout:600}).catch(()=>'')).slice(-1100));
    await shot('failure');throw e;
  }finally{await browser.close();}
}
exercise().catch(e=>{console.error(e);process.exitCode=1;});
