const {chromium}=require('playwright'),assert=require('node:assert/strict'),path=require('node:path'),fs=require('node:fs');
(async()=>{
 const root=path.resolve(__dirname,'../..'),out=path.resolve(process.argv[2]||'runtime/business-monitoring');fs.mkdirSync(out,{recursive:true});
 const {createServer,build,preview}=await import(root+'/web/node_modules/vite/dist/node/index.js');
 let server;
 if(process.argv.includes('--production')){
  const {hostConfig}=await import(root+'/web/vite.config.mjs');
  const config=hostConfig('scada',path.join(out,'built'));config.configFile=false;
  // Compile production components and CSS through the same Vite configuration;
  // the fixture itself intentionally cannot pass the production entry allowlist.
  config.plugins=config.plugins.slice(0,1);config.build.rollupOptions={input:root+'/web/tests/business-monitoring.html'};
  await build(config);server=await preview({...config,preview:{host:'127.0.0.1',port:0}});
 }else{
  server=await createServer({root:root+'/web',configFile:root+'/web/vite.config.mjs',server:{host:'127.0.0.1',port:0}});
  await server.listen();
 }
 let browser,page;const errors=[],checks=[];
 try{
  browser=await chromium.launch({executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
  for(const business of ['auxiliary','central','forward']){
   const context=await browser.newContext();page=await context.newPage();page.on('pageerror',e=>errors.push(e.message));
   await page.goto(`http://127.0.0.1:${server.httpServer.address().port}/tests/business-monitoring.html?business=${business}`);
   if(business==='auxiliary'){
    await page.locator('.aux-prototype-host .aux-app').waitFor();
    await page.waitForFunction(()=>window.fixture.calls.some(c=>c.path==='/api/v1/auxiliary/locations/published'));
    assert.equal(await page.getByRole('group',{name:'画面方式'}).count(),0);
    await page.getByRole('button',{name:'运行功能',exact:true}).click();
    assert.equal(await page.getByText(/图元画面|图形组态/).count(),0);
    await page.getByRole('button',{name:'关闭弹窗',exact:true}).click();
    for(const width of [1920,1366,1280,1001,1000,390]){
     await page.setViewportSize({width,height:width===390?844:width===1280?720:900});
     await page.screenshot({path:path.join(out,`${business}-${width}.png`),fullPage:true});
     const geometry=await page.locator('.aux-prototype-host').evaluate(host=>{const root=host.shadowRoot,rect=selector=>{const r=root.querySelector(selector).getBoundingClientRect();return {top:r.top,bottom:r.bottom,height:r.height};};return {app:rect('#app'),main:rect('.main'),dashboard:rect('.station-dashboard'),canvas:rect('.station-central')};});
     fs.writeFileSync(path.join(out,`${business}-${width}-geometry.json`),JSON.stringify(geometry,null,2));
     assert.ok(geometry.dashboard.height>150,`auxiliary ${width}: station dashboard collapsed ${JSON.stringify(geometry)}`);
     assert.ok(geometry.canvas.height>150,`auxiliary ${width}: station canvas collapsed`);
     if(width>1000)assert.ok(geometry.dashboard.bottom<=geometry.main.bottom+1,`auxiliary ${width}: dashboard clipped by main`);
    }
    await page.getByRole('button',{name:'卡片总览',exact:true}).click();
    assert.ok(await page.locator('.card-dashboard').isVisible());
    await page.getByRole('button',{name:'站区总览',exact:true}).click();
    await page.setViewportSize({width:1366,height:900});
    await page.getByRole('button',{name:'在线监测',exact:true}).click();
    await page.getByRole('heading',{name:'在线监测',exact:true}).waitFor();
    assert.ok(await page.locator('.module-workspace').isVisible());
    await page.screenshot({path:path.join(out,'auxiliary-monitoring-module.png'),fullPage:true});
    await page.evaluate(()=>{window.fixture.denied=true;window.fixture.refresh();});
    await page.getByText('当前无权读取辅控监控页面，请联系管理员。',{exact:true}).waitFor();
    assert.equal((await page.evaluate(()=>window.fixture.calls)).some(c=>c.path.startsWith('/api/v1/screens/')),false);
    checks.push('辅控：custom工程仍使用业务页面；无图元入口；位置接口可读；撤权不回退组态');
   }else if(business==='central'){
    await page.getByText('唯一组态运行画面',{exact:true}).waitFor();
    assert.equal(await page.locator('.aux-prototype-host').count(),0);
    for(const width of [1920,1366,390]){await page.setViewportSize({width,height:width===390?844:900});await page.screenshot({path:path.join(out,`${business}-${width}.png`),fullPage:true});}
    assert.equal((await page.evaluate(()=>window.fixture.calls)).some(c=>c.path.startsWith('/api/v1/auxiliary/')),false);
    checks.push('集控：仅原图形运行组件，无辅控业务页或位置接口调用');
   }else{
    await page.waitForTimeout(150);assert.deepEqual(await page.evaluate(()=>window.fixture.calls),[]);assert.equal(await page.locator('#root').innerText(),'');
    checks.push('采集转发：监控画面不挂载、不发画面请求');
   }
   await context.close();page=null;
  }
  assert.deepEqual(errors,[]);fs.writeFileSync(path.join(out,'browser.json'),JSON.stringify({checks,errors},null,2));console.log(checks.join('\n'));
 }catch(error){if(page)await page.screenshot({path:path.join(out,'failure.png'),fullPage:true});throw error;}
 finally{await browser?.close();if(server.close)await server.close();else await new Promise(resolve=>server.httpServer.close(resolve));}
})().catch(error=>{console.error(error);process.exitCode=1;});
