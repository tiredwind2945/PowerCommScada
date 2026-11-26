// Production pages in the common workspace host, isolated in-memory HTTP only.
const {chromium}=require('playwright'),assert=require('node:assert/strict'),path=require('node:path'),fs=require('node:fs');
(async()=>{
 const root=path.resolve(__dirname,'../..'),out=path.resolve(process.argv[2]||path.join(root,'runtime/auxiliary-appearance'));
 fs.mkdirSync(out,{recursive:true});
 const {createServer}=await import(root+'/web/node_modules/vite/dist/node/index.js');
 const server=await createServer({root:root+'/web',configFile:root+'/web/vite.config.mjs',server:{host:'127.0.0.1',port:0}});
 let browser,page;const checks=[],metrics=[],errors=[];
 const check=name=>{checks.push(name);console.log(name);};
 async function open(mode,business='auxiliary'){
  if(page)await page.context().close();
  page=await (await browser.newContext({viewport:{width:1366,height:768}})).newPage();
  page.on('pageerror',error=>errors.push(error.message));page.on('dialog',dialog=>dialog.accept());
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}/tests/auxiliary-shared-workflows.html?mode=${mode}&business=${business}`);
 }
 async function measure(name,selector,height){
  const facts=await page.locator(selector).first().evaluate(el=>{const s=getComputedStyle(el),r=el.getBoundingClientRect();return {height:r.height,font:s.fontSize,radius:s.borderRadius,color:s.color,background:s.backgroundColor,border:s.borderColor,padding:s.padding,display:s.display};});
  metrics.push({name,viewport:await page.evaluate(()=>innerWidth),...facts});
  if(height)assert.equal(facts.height,height,`${name} height`);
  return facts;
 }
 async function shot(name){
  assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1),`${name}: page overflow`);
  await page.screenshot({path:path.join(out,name+'.png'),fullPage:true});
 }
 async function views(name,checkView){
  for(const [width,height] of [[1920,1080],[1366,768],[390,844]]){await page.setViewportSize({width,height});if(checkView)await checkView();await shot(`${name}-${width}`);}
 }
 try{
  await server.listen();browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
  await open('creation');await page.getByRole('button',{name:'保存工程草稿',exact:true}).waitFor();await page.locator('input[type=file]').first().focus();assert.equal(await page.locator('.np-upload').first().evaluate(el=>getComputedStyle(el).outlineStyle),'solid');await page.keyboard.press('Escape');
  await views('modelling-import',async()=>{await measure('wizard step','.np-steps button',34);await measure('bottom actions','.pc-task-actions button',42);await measure('file upload','.np-upload');});
  await page.setViewportSize({width:1366,height:768});await page.getByRole('button',{name:/下一步：工程信息/}).click();
  await views('modelling-fields',async()=>{const input=await measure('modelling field','.pc-field input',40);assert.equal(input.radius,'6px');assert.equal(input.font,'13px');});
  await page.getByRole('button',{name:/下一步：采集与检查/}).click();const advanced=page.locator('summary').filter({hasText:'高级参数'}).first();await advanced.focus();await page.keyboard.press('Enter');assert.equal(await advanced.evaluate(el=>el.parentElement.open),true);
  await views('modelling-connection',async()=>{await measure('modelling select','.pc-field select',40);});
  await page.setViewportSize({width:1366,height:768});await page.evaluate(()=>document.body.style.zoom='2');
  await page.getByRole('button',{name:'保存工程草稿',exact:true}).scrollIntoViewIfNeeded();await shot('modelling-css200');
  await page.getByRole('button',{name:'保存工程草稿',exact:true}).click();await page.waitForFunction(()=>window.fixture.commits===1);
  check('建模三步骤在三尺寸下控件34/40/42，200%放大后保存可达');

  await open('mapping');await page.getByRole('button',{name:'编辑采集配置',exact:true}).click();await page.getByText('查看地址候选（前 20 项）',{exact:true}).click();
  await views('mapping',async()=>{await measure('mapping field','.pc-field input',40);await measure('mapping download','.pc-task-inline-actions button',34);await measure('mapping import','.pc-task-file-action',34);await measure('mapping footer','.pc-task-actions button',42);});
  await page.setViewportSize({width:1366,height:768});await page.evaluate(()=>document.body.style.zoom='2');await page.getByRole('checkbox',{name:/已核对采集连接/}).check();
  await page.getByRole('button',{name:'检查并生成采集配置',exact:true}).scrollIntoViewIfNeeded();await shot('mapping-css200');assert.equal(await page.getByRole('button',{name:'检查并生成采集配置',exact:true}).isEnabled(),true);
  check('映射使用相同表单与操作栏，宽表局部滚动，200%确认与生成可达');

  let auxiliary;
  for(const business of ['auxiliary','central']){
   await open('alarms',business);await page.locator('[data-rule-id="rule-1"]').waitFor();
   const style=await measure(`${business} alarm filter`,'#alarm-current-filters select',34);
   const refresh=await measure(`${business} alarm refresh`,'.pc-alarm-query button',34);
   const table=await measure(`${business} alarm table`,'.pc-alarm-table th');
   if(business==='auxiliary')auxiliary={style,refresh,table};else assert.deepEqual({style,refresh,table},auxiliary);
   await views(`${business}-alarms`);
  }
  check('辅控与集控告警页使用同一结构，筛选、刷新和表格样式读回一致');
  await page.setViewportSize({width:390,height:844});await page.getByText('批量确认与检修',{exact:true}).click();await page.getByRole('button',{name:'批量确认当前筛选（3）',exact:true}).click();
  await shot('alarm-confirmation-390');assert.equal(await page.getByRole('button',{name:'确认清单中的发生',exact:true}).isVisible(),true);
  await page.getByRole('button',{name:'取消批量确认',exact:true}).click();
  await page.setViewportSize({width:1366,height:768});await page.evaluate(()=>document.body.style.zoom='2');await shot('alarm-css200');
  await page.evaluate(()=>document.body.style.zoom='1');await page.evaluate(()=>{window.fixture.records.length=0;});await page.getByRole('button',{name:'刷新状态',exact:true}).click();await page.getByText('当前筛选范围内没有告警状态。',{exact:true}).waitFor();await shot('alarm-empty');
  await page.evaluate(()=>{window.fixture.denied=true;});await page.getByRole('button',{name:'刷新状态',exact:true}).click();await page.getByText('当前无告警权限',{exact:true}).waitFor();await shot('alarm-denied');
  check('告警窄屏确认清单、200%放大、空结果与撤权显示正常');
  for(const business of ['auxiliary','central']){await open('alarm-editor',business);await page.getByRole('button',{name:'新建规则',exact:true}).click();await page.locator('form.pc-alarm-editor').waitFor();await views(`${business}-alarm-editor`,async()=>{await measure(`${business} alarm editor input`,'form.pc-alarm-editor .pc-alarm-fields input:not([type=checkbox])',40);});}
  check('公共告警样式调整后，两业务规则编辑器仍可正常打开，表单40px且窄屏无整页横滚');
  await open('creation');await page.goto(page.url()+'&standalone=1');await page.getByRole('button',{name:/下一步：工程信息/}).click();await measure('standalone standard field','.pc-field input',40);await shot('standalone-fields');check('共享Field标准变体在无AppShell的独立宿主仍为40px');
  assert.deepEqual(errors,[]);fs.writeFileSync(path.join(out,'appearance.json'),JSON.stringify({passed:true,scope:'production components/common host; isolated HTTP; CSS zoom 200%',checks,metrics,errors},null,2)+'\n');
 }catch(error){if(page){await page.screenshot({path:path.join(out,'failure.png'),fullPage:true});fs.writeFileSync(path.join(out,'failure.json'),JSON.stringify({error:error.message,checks,metrics,text:await page.locator('body').innerText()},null,2));}throw error;}
 finally{if(browser)await browser.close();await server.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
