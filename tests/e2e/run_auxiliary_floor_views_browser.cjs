// Exercise the production location surface with the isolated PDF fixture.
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
      // A fixed canvas can still contain a zoomed camera. Check its projected anchors too.
      result.stage=rect(host.querySelector('.floor3d-stage'));
      result.pins=Object.fromEntries([...host.querySelectorAll('.floor3d-pin')].map(pin=>[pin.dataset.equipmentId,rect(pin)]));
    }
    return result;
  },selector[mode]);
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
      const pin=page.locator('.floor3d-pin[data-equipment-id="main-1f-s2"]');
      for(const pressed of [true,false]){
        await pin.click();
        await page.locator('.floor3d-pin[data-equipment-id="main-1f-s2"][aria-pressed='+pressed+']').waitFor();
        await frames(page,5);
        assert.deepEqual((await measure(page,mode)).pins,initial.get(mode).pins,'pin selection moved the labels');
      }
      await page.locator('.floor3d-tools').getByRole('button',{name:'放大',exact:true}).click();
      await frames(page,3);
      const zoomed=await measure(page,mode);
      assert.notDeepEqual(zoomed.pins,initial.get(mode).pins);
      await pin.click();
      await page.locator('.floor3d-pin[aria-pressed=true]').waitFor();
      await frames(page,5);
      assert.deepEqual((await measure(page,mode)).pins,zoomed.pins,'pin selection changed the zoomed view');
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
    await expectFitted(to);
    console.log(from+' → '+to+' OK');
    from=to;
  }
  await expectFitted(spatial);
  await zoom(spatial);
  for(const level of [2,1]){
    await page.getByRole('tab',{name:new RegExp(level+'F · 主控楼')}).click();
    await page.locator('.floor3d-pin[data-equipment-id="main-'+level+'f-s2"]').waitFor();
  }
  await expectFitted(spatial);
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
    await page.goto('http://127.0.0.1:'+server.httpServer.address().port+'/tests/auxiliary-spatial-floors.html');
    await run(page);
    assert.deepEqual(errors,[]);
    console.log('2F → 1F OK');
  }finally{
    await browser?.close();
    await server.close();
  }
})().catch(error=>{console.error(error);process.exitCode=1;});
