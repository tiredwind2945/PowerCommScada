// Real production components, isolated HTTP and browser storage only.
const {chromium}=require('playwright'),assert=require('node:assert/strict'),path=require('node:path'),fs=require('node:fs');
(async()=>{
 const root=path.resolve(__dirname,'../..'),out=path.resolve(process.argv[2]||path.join(root,'runtime/auxiliary-shared-workflows'));
 fs.mkdirSync(out,{recursive:true});
 const {createServer}=await import(root+'/web/node_modules/vite/dist/node/index.js');
 const server=await createServer({root:root+'/web',configFile:root+'/web/vite.config.mjs',server:{host:'127.0.0.1',port:0}});
 const checks=[],errors=[],layout=[];let browser,page;
 const check=(name,facts={})=>{checks.push({name,...facts});console.log(name);};
 const pending=()=>page.evaluate(()=>Object.keys(localStorage).filter(key=>key.startsWith('powercomm.configuration:')));
 const posts=pathname=>page.evaluate(pathname=>window.fixture.calls.filter(call=>call.path===pathname&&call.method==='POST').length,pathname);
 async function open(mode,extra=''){
  if(page)await page.context().close();
  const context=await browser.newContext({viewport:{width:1366,height:900}});page=await context.newPage();page.on('pageerror',error=>errors.push(error.message));page.on('dialog',dialog=>dialog.accept());
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}/tests/auxiliary-shared-workflows.html?mode=${mode}${extra}`);
 }
 try{
  await server.listen();browser=await chromium.launch({executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
  await open('creation');await page.getByRole('button',{name:'保存工程草稿',exact:true}).waitFor();
  await page.evaluate(()=>{window.fixture.loseNext=true;});await page.getByRole('button',{name:'保存工程草稿',exact:true}).click();
  await page.getByRole('button',{name:'重新读取核验',exact:true}).waitFor();
  assert.deepEqual(await pending(),['powercomm.configuration:engineering:operator-1:p']);assert.equal(await posts('/api/v1/engineering/setup'),1);
  await page.reload();await page.getByRole('button',{name:'重新读取核验',exact:true}).waitFor();
  assert.equal(await page.getByRole('button',{name:'保存工程草稿',exact:true}).isEnabled(),false);
  await page.evaluate(()=>{window.fixture.receiptAvailable=true;window.fixture.readable=false;});await page.getByRole('button',{name:'重新读取核验',exact:true}).click();
  await page.getByText('当前草稿暂不可读',{exact:true}).waitFor();assert.equal((await pending()).length,1);assert.equal(await posts('/api/v1/engineering/setup'),1);
  for(const [width,height] of [[1920,1080],[1366,768],[390,844]]){await page.setViewportSize({width,height});await page.screenshot({path:path.join(out,`recovery-${width}.png`),fullPage:true});assert.equal(await page.getByRole('button',{name:'重新读取核验',exact:true}).isEnabled(),true);layout.push(await page.getByRole('button',{name:'重新读取核验',exact:true}).evaluate(button=>({page:'recovery',viewport:innerWidth,buttonHeight:button.getBoundingClientRect().height,fontSize:getComputedStyle(button).fontSize,borderRadius:getComputedStyle(button).borderRadius,formDisabled:document.querySelector('.np-form-fields').disabled})));}
  await page.setViewportSize({width:1366,height:768});await page.evaluate(()=>{document.body.style.zoom='2';});await page.getByRole('button',{name:'重新读取核验',exact:true}).scrollIntoViewIfNeeded();
  const zoomBox=await page.getByRole('button',{name:'重新读取核验',exact:true}).boundingBox();assert.ok(zoomBox.x>=0&&zoomBox.x+zoomBox.width<=1366);assert.equal(await page.getByRole('button',{name:'重新读取核验',exact:true}).isEnabled(),true);
  await page.screenshot({path:path.join(out,'recovery-css200.png'),fullPage:true});await page.evaluate(()=>{document.body.style.zoom='1';});
  await page.evaluate(()=>{window.fixture.readable=true;});await page.getByRole('button',{name:'重新读取核验',exact:true}).click();
  await page.waitForFunction(()=>!Object.keys(localStorage).some(key=>key.startsWith('powercomm.configuration:')));await page.getByRole('button',{name:'保存工程草稿',exact:true}).click();
  await page.waitForFunction(()=>window.fixture.commits>=2);assert.equal(await posts('/api/v1/engineering/setup'),2);assert.equal(await posts('/api/v1/engineering/generate'),0);
  check('建模按当前用户恢复，读回失败保持原号，核验成功后可再次保存');

  await open('parent');await page.getByRole('button',{name:'保存工程草稿',exact:true}).waitFor();await page.evaluate(()=>{window.fixture.loseNext=true;});
  await page.getByRole('button',{name:'保存工程草稿',exact:true}).click();await page.getByRole('button',{name:'重新读取核验',exact:true}).waitFor();
  await page.reload();await page.getByRole('button',{name:'重新读取核验',exact:true}).waitFor();await page.evaluate(()=>{window.fixture.receiptAvailable=true;});
  await page.getByRole('button',{name:'重新读取核验',exact:true}).click();await page.waitForFunction(()=>!Object.keys(localStorage).some(key=>key.startsWith('powercomm.configuration:')));
  await page.getByRole('button',{name:'下一步：工程信息',exact:false}).click();await page.getByRole('button',{name:'下一步：采集与检查',exact:false}).click();
  await page.getByRole('button',{name:'检查并生成草稿',exact:true}).click();await page.getByRole('button',{name:'继续配置采集与查看工程预览',exact:true}).click();
  await page.getByRole('button',{name:'编辑采集配置',exact:true}).waitFor();assert.equal(await page.getByRole('button',{name:'编辑采集配置',exact:true}).isEnabled(),true);
  for(const [width,height] of [[1920,1080],[1366,768],[390,844]]){await page.setViewportSize({width,height});assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1));await page.screenshot({path:path.join(out,`parent-preview-${width}.png`),fullPage:true});}
  check('真实ProjectSetup父子共用同一客户端，恢复后解除父页限制并可继续映射');

  await open('mapping');await page.getByRole('button',{name:'编辑采集配置',exact:true}).click();
  await page.getByRole('checkbox',{name:/已核对采集连接及全部地址/}).check();await page.evaluate(()=>{window.fixture.loseNext=true;});
  await page.getByRole('button',{name:'检查并生成采集配置',exact:true}).click();await page.getByRole('button',{name:'重新读取并核验保存结果',exact:true}).waitFor();
  assert.equal(await posts('/api/v1/engineering/generate'),0);assert.deepEqual(await pending(),['powercomm.configuration:engineering:operator-1:p']);
  await page.reload();await page.getByRole('button',{name:'重新读取并核验保存结果',exact:true}).waitFor();await page.evaluate(()=>{window.fixture.receiptAvailable=true;});
  await page.getByRole('button',{name:'重新读取并核验保存结果',exact:true}).click();await page.waitForFunction(()=>!Object.keys(localStorage).some(key=>key.startsWith('powercomm.configuration:')));
  assert.equal(await posts('/api/v1/engineering/generate'),0);await page.getByRole('button',{name:'编辑采集配置',exact:true}).click();await page.getByRole('checkbox',{name:/已核对采集连接及全部地址/}).check();
  await page.getByRole('button',{name:'检查并生成采集配置',exact:true}).click();await page.getByText(/采集配置已生成：1 条通道/).waitFor();assert.equal(await posts('/api/v1/engineering/generate'),1);
  check('采集映射共用原号恢复，核验不自动生成，明确再次提交才生成');

  await open('monitor');await page.locator('[data-health-pending]').waitFor();await page.locator('[data-health-pending]').click();
  await page.getByText('批量确认与检修',{exact:true}).click();await page.getByRole('button',{name:'批量确认当前筛选（3）',exact:true}).waitFor();assert.equal(await page.locator('#alarm-results').count(),0);assert.equal(await posts('/api/v1/alarms/ack'),0);
  for(const [width,height] of [[1920,1080],[1366,768],[390,844]]){await page.setViewportSize({width,height});await page.screenshot({path:path.join(out,`shared-alarms-${width}.png`),fullPage:true});}
  await page.getByRole('button',{name:'批量确认当前筛选（3）',exact:true}).click();await page.getByRole('region',{name:'批量确认清单',exact:true}).waitFor();assert.equal(await posts('/api/v1/alarms/ack'),0);
  await page.evaluate(()=>{window.fixture.ackFailure=true;});await page.getByRole('button',{name:'确认清单中的发生',exact:true}).click();
  await page.getByText(/批量确认已停止或完成/).waitFor();assert.equal(await posts('/api/v1/alarms/ack'),1);
  check('监控概况转到统一告警页，批量先预览，首项未知停止后续确认');

  await open('monitor','&large=1');await page.locator('[data-health-pending]').waitFor();await page.locator('[data-health-pending]').click();
  await page.getByText('批量确认与检修',{exact:true}).click();await page.getByRole('button',{name:'批量确认当前筛选（51）',exact:true}).waitFor();assert.equal(await page.getByRole('button',{name:'批量确认当前筛选（51）',exact:true}).isEnabled(),false);
  assert.equal(await posts('/api/v1/alarms/ack'),0);check('统一告警页保留每批最多50条的界限');

  await open('monitor');await page.locator('[data-health-pending]').waitFor();await page.evaluate(()=>window.fixture.surface.openDevice('e'));
  await page.getByRole('button',{name:'查看告警中心',exact:true}).click();await page.getByText('批量确认与检修',{exact:true}).click();await page.getByRole('button',{name:'批量确认当前筛选（3）',exact:true}).waitFor();
  assert.equal(await page.evaluate(()=>window.fixture.opened),1);assert.equal(await posts('/api/v1/alarms/ack'),0);check('设备详情告警入口共用统一页');
  await open('monitor');await page.locator('[data-health-pending]').waitFor();await page.evaluate(()=>{window.fixture.denied=true;});await page.locator('[data-health-pending]').click();
  await page.getByText('当前无告警权限',{exact:true}).waitFor();assert.equal(await page.getByRole('button',{name:/批量确认当前筛选/}).count(),0);assert.equal(await posts('/api/v1/alarms/ack'),0);check('告警撤权显示统一拒绝状态且不发送确认');
  await open('monitor','&preview=1');await page.locator('[data-health-pending]').waitFor();await page.evaluate(()=>window.fixture.surface.openDevice('e'));await page.getByRole('button',{name:'查看告警中心',exact:true}).click();
  assert.equal(await page.evaluate(()=>window.fixture.opened),0);assert.equal(await posts('/api/v1/alarms/ack'),0);check('草稿预览告警入口不进入运行处理');
  await page.setViewportSize({width:683,height:384});await page.evaluate(()=>{document.body.style.zoom='2';});await page.screenshot({path:path.join(out,'monitor-css200.png'),fullPage:true});
  assert.deepEqual(errors,[]);fs.writeFileSync(path.join(out,'browser.json'),JSON.stringify({passed:true,scope:'production components / isolated in-memory HTTP; CSS zoom only',checks,layout,errors},null,2)+'\n');
 }catch(error){if(page)await page.screenshot({path:path.join(out,`failure-${Date.now()}.png`),fullPage:true});const detail=page?{text:await page.locator('body').innerText(),calls:await page.evaluate(()=>window.fixture?.calls)}:{};fs.writeFileSync(path.join(out,`browser-failure-${Date.now()}.json`),JSON.stringify({message:error.message,checks,errors,...detail},null,2));throw error;}
 finally{if(browser)await browser.close();await server.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
