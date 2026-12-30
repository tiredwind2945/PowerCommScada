// Exercise the production location surface with isolated PDF and GLB fixtures.
const assert=require('node:assert/strict');
const path=require('node:path');
const {chromium}=require('playwright');

const flat='平面图',relief='2.5D',spatial='三维';
const selector={[flat]:'.aux-location-plan',[relief]:'.aux-cutaway',[spatial]:'.floor3d-canvas canvas'};
const frames=(page,count)=>page.evaluate(async n=>{
  for(let i=0;i<n;i++)await new Promise(resolve=>requestAnimationFrame(resolve));
},count);

async function measure(page,mode){
  return page.locator('.aux-location-canvas').evaluate((host,selector)=>{
    const map=host.querySelector(selector),box=host.getBoundingClientRect();
    const rect=element=>{
      const r=element.getBoundingClientRect();
      return [r.left-box.left,r.top-box.top,r.width,r.height].map(x=>Math.round(x*10)/10);
    };
    const result={zoomed:host.hasAttribute('data-map-zoomed'),map:rect(map)};
    if(map.tagName==='CANVAS'){
      // Collision avoidance can obscure small camera changes. Read the rendered transform too.
      const gl=map.getContext('webgl2'),program=gl.getParameter(gl.CURRENT_PROGRAM);
      // A reconstructed orthonormal basis can have round-off at zero.
      const matrix=name=>Array.from(gl.getUniform(program,gl.getUniformLocation(program,name)),n=>Math.abs(n)<1e-12?0:n);
      result.view=matrix('viewMatrix');
      result.projection=matrix('projectionMatrix');
      result.origin=[box.left,box.top];
      result.stage=rect(host.querySelector('.floor3d-stage'));
      result.pins=Object.fromEntries([...host.querySelectorAll('.floor3d-pin')].map(pin=>[pin.dataset.equipmentId,rect(pin)]));
      result.labels=[...host.querySelectorAll('.floor3d-room,.floor3d-card,.floor3d-leader')].map(rect);
    }
    return result;
  },selector[mode]);
}

async function checkSelection(page,before,ids){
  let selected=await page.locator('.floor3d-pin[aria-pressed=true]').evaluateAll(rows=>rows[0]?.dataset.equipmentId||'');
  for(const id of ids){
    const pin=page.locator('.floor3d-pin[data-equipment-id="'+id+'"]');
    const label=await pin.getAttribute('aria-label');
    await pin.click();
    selected=selected===id?'':id;
    // Remove hover so a tooltip cannot pass for an actual selection.
    await page.mouse.move(1,1);
    await frames(page,5);
    const pressed=await page.locator('.floor3d-pin[aria-pressed=true]').evaluateAll(pins=>pins.map(p=>p.dataset.equipmentId));
    assert.deepEqual(pressed,selected?[id]:[]);
    const details=await page.locator('.floor3d-labels [data-device-label] strong').allTextContents();
    assert.deepEqual(details,selected?[label.split(' · ')[0]]:[]);
    assert.deepEqual(await measure(page,spatial),before,'selection changed the floor or labels at '+id);
  }
}

const cameraMatrices=canvas=>canvas.evaluate(canvas=>{
  const gl=canvas.getContext('webgl2'),program=gl.getParameter(gl.CURRENT_PROGRAM);
  const read=name=>Array.from(gl.getUniform(program,gl.getUniformLocation(program,name)),n=>Math.abs(n)<1e-12?0:n);
  // The sample grid draws the same final mesh before and after selection.
  // Its shader can optimise away the independent view matrix.
  return [read(gl.getUniformLocation(program,'viewMatrix')?'viewMatrix':'modelViewMatrix'),read('projectionMatrix')];
});

async function runDeviceModels(page,url){
  for(const [query,pump,level] of [
    ['','[data-instance=drain_pump]','[data-instance=level_transmitter]'],
    ['?unbound&site','[data-marker=pump]','[data-marker=level]'],
    ['?unbound','[data-equipment-id=pump]','[data-equipment-id=level]'],
  ]){
    await page.goto(url+query);
    await page.locator('[data-view=water]:visible').first().click();
    await page.locator('.module-view-tabs [data-mode=cards]').click();
    await page.locator('.aux-device-list tr[data-dom-key=pump] td').first().click();
    const scene=page.locator('.aux-spatial');
    const selected=scene.locator(pump+'[aria-pressed=true]');
    await selected.waitFor();
    if(query==='?unbound'){
      await scene.getByRole('button',{name:'恢复全景',disabled:false}).waitFor();
      assert.match(await scene.locator('footer').innerText(),/未定位/);
      assert.equal(await selected.getAttribute('data-model'),'pump');
      assert.equal(await scene.locator(level).getAttribute('data-model'),'level');
      assert.equal(await scene.locator('select[aria-label="定位场景设备"] optgroup option').count(),2);
    }
    await frames(page,6);
    // The site draws its marker overlay last, whose shader has no view matrix.
    // Each badge grows upwards when selected. Its bottom centre tracks the anchor.
    const camera=()=>query.includes('&site')?scene.locator('[data-marker]').evaluateAll(nodes=>nodes.map(node=>{
      const offset=new DOMMatrix(node.style.transform);
      return [node.dataset.marker,Math.round(offset.m41+node.offsetWidth/2),offset.m42+node.offsetHeight];
    }).sort()):cameraMatrices(scene.locator('canvas'));
    const before=await camera();
    await scene.locator(level).click();
    await scene.locator(level+'[aria-pressed=true]').waitFor();
    await frames(page,6);
    assert.deepEqual(await camera(),before,'visible model selection changed camera '+query);
    await page.locator('[data-show-in-list=level]').click();
    await page.locator('.aux-device-list tr[aria-current=true][data-dom-key=level]').waitFor();
    console.log('List ↔ model OK',pump);
  }
}

async function runStation(page){
  const stationTab=page.locator('.aux-home-view-switch [data-spatial-open=overview]');
  const station=page.locator('[data-aux-spatial-root=overview]');
  const building=station.locator('.spatial-badge[data-instance=controlBuilding]');
  const levels=station.locator('.station-floor-badge');
  const floorTab=page.locator('.aux-home-station-tools .birdseye-floor-tab').filter({hasText:'2F'});
  const back=page.getByRole('button',{name:'返回三维站区',exact:true});
  const configure=data=>page.evaluate(data=>window.fixture.update(data),data);
  const canvas=station.locator('canvas');
  const camera=()=>cameraMatrices(canvas);
  const control=label=>station.getByRole('button',{name:label,exact:true});
  const level=id=>levels.locator('strong').filter({hasText:id});
  const floorTools=page.locator('.floor3d-tools');
  const floorViews=new Map();
  const floorReady=async id=>{
    await page.locator('.floor3d-pin[data-equipment-id="'+id+'"]').waitFor();
    await frames(page,6);
    assert.equal(await stationTab.getAttribute('aria-pressed'),'true');
    assert.equal(await page.locator('.aux-floor-viewbar [aria-pressed=true]').innerText(),spatial);
    assert.equal(await page.locator('.floor3d-pin[aria-pressed=true]').count(),0);
    const entry=await measure(page,spatial);
    if(!floorViews.has(id)){
      await floorTools.getByRole('button',{name:'恢复楼层全景'}).click();
      await frames(page,5);
      floorViews.set(id,await measure(page,spatial));
    }
    assert.deepEqual(entry,floorViews.get(id),id+' did not open at the full floor extent');
    await frames(page,10);
    assert.deepEqual(await measure(page,spatial),entry,id+' camera drifted after entry');
    return entry;
  };
  const returnToStation=async button=>{
    await button.click();
    await building.waitFor();
    await frames(page,6);
    assert.deepEqual(await camera(),original,'return must restore the pre-expansion station camera');
    await frames(page,10);
    assert.deepEqual(await camera(),original,'station camera drifted after return');
  };

  await stationTab.click();
  await building.waitFor();
  await frames(page,6);
  const initial=await camera();
  await control('放大').click();
  const rect=await canvas.boundingBox();
  await page.mouse.move(rect.x+50,rect.y+65);
  await page.mouse.down();
  await page.mouse.move(rect.x+78,rect.y+60,{steps:4});
  await page.mouse.up();
  await frames(page,6);
  const original=await camera();
  assert.notDeepEqual(original,initial,'manual station camera change expected');

  // A denied sibling must leave neither partial layers nor stale hit targets.
  await configure({target:'main-2f',denied:true});
  await building.click();
  await station.getByText(/无法读取控制楼/).waitFor();
  assert.equal(await levels.count(),0);
  await control('收起楼层').click();
  await building.waitFor();
  await frames(page,5);
  assert.deepEqual(await camera(),original);
  await configure({denied:false,delay:1200});
  await building.click();
  await page.waitForFunction(()=>window.fixture.calls.some(c=>c.screenId==='main-2f'&&c.status==='pending'));
  await control('收起楼层').click();
  await page.waitForFunction(()=>window.fixture.calls.some(c=>c.screenId==='main-2f'&&c.status==='aborted'));
  await configure({delay:0,target:''});

  await building.click();
  await level('1F').waitFor();
  await level('2F').waitFor();
  assert.deepEqual(await levels.locator('strong').allTextContents(),['1F','2F'],'omit annex and other stations');
  await page.waitForTimeout(550);
  await frames(page,4);
  await level('2F').hover();
  await frames(page,4);
  const exploded=await camera();
  assert.notDeepEqual(exploded,original);
  await levels.filter({hasText:'1F'}).getByText('1 条告警').waitFor();
  await configure({alarm:false});
  await levels.filter({hasText:'1F'}).getByText('正常').waitFor();
  await frames(page,5);
  assert.deepEqual(await camera(),exploded,'alarm changes must not refit the cutaway');
  await level('1F').hover();
  await level('1F').click();
  const full=await floorReady('main-1f-s2');
  assert.equal(Object.keys(full.pins).length,3);
  await checkSelection(page,full,['main-1f-s2','main-1f-s3','main-1f-s3']);
  await page.locator('.aux-floor-viewbar').getByText(flat,{exact:true}).click();
  await page.locator(selector[flat]).waitFor();
  await floorTab.click();
  const upper=await floorReady('main-2f-s1');
  await floorTools.getByRole('button',{name:'放大',exact:true}).click();
  await frames(page,5);
  assert.notDeepEqual((await measure(page,spatial)).projection,upper.projection);
  await returnToStation(back);

  // A direct shortcut takes the same route with no prerequisite building selection.
  await floorTab.click();
  await floorReady('main-2f-s1');
  await returnToStation(stationTab);
  await page.emulateMedia({reducedMotion:'reduce'});
  await building.click();
  await level('2F').waitFor();
  await frames(page,5);
  assert.deepEqual(await camera(),exploded);
  // Ray pick the middle of the upper slab, away from the label at its left edge.
  const box=await canvas.boundingBox(),tag=await level('2F').boundingBox();
  await page.mouse.click(box.x+box.width/2,tag.y+tag.height/2);
  await floorReady('main-2f-s1');
  await page.getByRole('button',{name:'站区鸟瞰',exact:true}).first().click();
  await page.locator('.birdseye-scene').waitFor();
  await floorTab.click();
  await page.locator(selector[relief]).waitFor();
  assert.equal(await back.count(),0);
  console.log('Station cutaway, permissions, camera, drawing and floor navigation OK');
}

async function run(page){
  const view=page.locator('.aux-floor-viewbar'),initial=new Map();
  await page.locator('[data-view=environment]:visible').first().click();
  await page.locator('[data-mode=map]').click();
  await page.locator('.plan-marker[data-equipment-id="main-1f-s2"]').waitFor();
  async function expectFitted(mode){
    await view.getByText(mode,{exact:true}).click();
    await page.locator(mode===spatial?'.floor3d-pin':selector[mode]).first().waitFor();
    await frames(page,5);
    const current=await measure(page,mode);
    assert.equal(current.zoomed,false,mode+' retained the previous viewport');
    assert.ok(current.map[2]>0&&current.map[3]>0);
    if(mode===spatial){
      assert.deepEqual(current.map,current.stage,'WebGL layout must not grow with the drawing buffer');
      assert.equal(Object.keys(current.pins).length,3,'the full floor must be visible');
    }
    if(!initial.has(mode))initial.set(mode,current);
    assert.deepEqual(current,initial.get(mode),mode+' did not return to the full floor');
    await frames(page,15);
    assert.deepEqual(await measure(page,mode),current,mode+' changed without input');
  }
  async function zoom(mode){
    if(mode===spatial){
      const a='main-1f-s2',b='main-1f-s3';
      await checkSelection(page,initial.get(mode),[a,b,a,a]);
      await page.locator('.floor3d-tools').getByRole('button',{name:'放大',exact:true}).click();
      await frames(page,3);
      const zoomed=await measure(page,mode);
      assert.notDeepEqual(zoomed.pins,initial.get(mode).pins);
      assert.notDeepEqual(zoomed.projection,initial.get(mode).projection);
      await checkSelection(page,zoomed,[a,b,a]);
    }else{
      const device=mode===flat?'.plan-marker':'.aux-relief-symbol';
      await page.locator(device+'[aria-pressed=false]').first().click();
      const r=await page.locator('.aux-location-canvas').boundingBox();
      await page.mouse.move(r.x+r.width/2,r.y+r.height/2);
      await page.mouse.wheel(0,-350);
      await page.locator('.aux-location-canvas[data-map-zoomed]').waitFor();
      assert.ok((await measure(page,mode)).map[2]>initial.get(mode).map[2]);
    }
  }
  for(const mode of [flat,relief,spatial,flat])await expectFitted(mode);
  let from=flat;
  for(const to of [relief,spatial,relief,flat,spatial,flat]){
    await zoom(from);
    const selected=()=>page.locator('.aux-position-sidebar [data-select-device][aria-pressed=true]')
      .evaluateAll(rows=>rows.map(row=>row.dataset.selectDevice));
    const before=await selected();
    assert.equal(before.length,1,'expected a selected device in '+from);
    await expectFitted(to);
    assert.deepEqual(await selected(),before,'lost selection on '+from+' → '+to);
    console.log(from+' → '+to+' OK');
    from=to;
  }
  await expectFitted(spatial);
  await zoom(spatial);
  await page.getByRole('tab',{name:/2F · 主控楼/}).click();
  await page.locator('.floor3d-card').filter({hasText:'蓄电池室'}).click();
  await page.locator('.floor3d-pin[data-equipment-id="main-2f-s3"]').waitFor();
  await frames(page,5);
  assert.ok(await page.locator('.floor3d-leader').count(),'adjacent sensors must exercise label displacement');
  const a='main-2f-s2',b='main-2f-s3';
  const focused=await measure(page,spatial);
  await checkSelection(page,focused,[a,b,a,b,b]);
  const {x,y}=await page.locator(selector[spatial]).boundingBox();
  await page.mouse.move(x+40,y+60);
  await page.mouse.down();
  await page.mouse.move(x+100,y+80,{steps:5});
  await page.mouse.up();
  await frames(page,5);
  const rotated=await measure(page,spatial);
  assert.notDeepEqual(rotated.view,focused.view,'drag must rotate the camera');
  await checkSelection(page,rotated,[b,a,a]);
  console.log('Adjacent device selection, switching and deselection OK');
  await page.getByRole('tab',{name:/1F · 主控楼/}).click();
  await page.locator('.floor3d-pin[data-equipment-id="main-1f-s2"]').waitFor();
  await expectFitted(spatial);
  const first='main-1f-s2';
  const row=id=>page.locator('.aux-device-list tr[data-dom-key="'+id+'"]');
  const highlighted=id=>page.locator('.aux-device-list tr[aria-current=true][data-dom-key="'+id+'"]');
  await page.locator('.floor3d-pin[data-equipment-id="'+first+'"]').click();
  await page.locator('[data-show-in-list="'+first+'"]').click();
  await highlighted(first).waitFor();
  await row(a).locator('td').first().click();
  await page.locator('.floor3d-pin[aria-pressed=true][data-equipment-id="'+a+'"]').waitFor();
  await page.locator('.aux-position-sidebar [data-select-device="'+a+'"][aria-pressed=true]').waitFor();
  assert.equal(await page.getByRole('tab',{name:/2F · 主控楼/}).getAttribute('aria-selected'),'true');
  await page.locator('.module-view-tabs [data-mode=cards]').click();
  await highlighted(a).waitFor();
  console.log('3D selection → list → another floor → list OK');
}

(async()=>{
  const root=path.resolve(__dirname,'../../web');
  const {createServer}=await import(path.join(root,'node_modules/vite/dist/node/index.js'));
  const server=await createServer({root,configFile:path.join(root,'vite.config.mjs'),server:{host:'127.0.0.1',port:0}});
  let browser;
  try{
    await server.listen();
    browser=await chromium.launch({executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome',
      headless:true,args:['--use-angle=swiftshader','--enable-unsafe-swiftshader']});
    const page=await browser.newPage({viewport:{width:1600,height:920},deviceScaleFactor:1.25});
    const errors=[];
    page.on('pageerror',e=>errors.push(e.message));
    const url='http://127.0.0.1:'+server.httpServer.address().port+'/tests/auxiliary-spatial-floors.html';
    await runDeviceModels(page,url.replace('-floors.html','.html'));
    await page.goto(url);
    await runStation(page);
    await page.emulateMedia({reducedMotion:'no-preference'});
    await page.goto(url+'?adjacent');
    await run(page);
    assert.deepEqual(errors,[]);
    console.log('2F → 1F OK');
  }finally{
    await browser?.close();
    await server.close();
  }
})().catch(error=>{console.error(error);process.exitCode=1;});
