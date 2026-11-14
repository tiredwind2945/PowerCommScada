const assert=require('node:assert/strict');
const path=require('node:path');
const {chromium}=require(require.resolve('playwright',{paths:[path.resolve(__dirname)]}));
(async()=>{
 const origin=process.argv[2]||'http://127.0.0.1:18195';assert.match(origin,/^http:\/\/(127\.0\.0\.1|localhost):\d+$/);
 const browser=await chromium.launch({headless:true,executablePath:process.env.POWERCOMM_TEST_CHROME||'/usr/bin/google-chrome',args:['--no-sandbox']});const results=[];
 try{for(const business of ['forward','auxiliary','central'])for(const mode of ['desktop','narrow','zoom']){
  const page=await browser.newPage({viewport:mode==='narrow'?{width:390,height:844}:{width:1440,height:1000}});const errors=[];page.on('pageerror',e=>errors.push(e.message));
  await page.goto(origin+'/audit-archive/');await page.getByLabel('业务',{exact:true}).selectOption(business);if(mode==='zoom')await page.addStyleTag({content:':root {zoom:2}'});
  await page.getByText('查看详情',{exact:true}).click();await page.getByRole('button',{name:'查看归档原文',exact:true}).click();
  await page.getByRole('region',{name:'归档原文',exact:true}).waitFor();await page.getByText('原始详情与核验依据',{exact:true}).click();assert.match(await page.getByRole('region',{name:'归档原文',exact:true}).innerText(),/归档中文原文/);assert.match(await page.getByRole('region',{name:'归档原文',exact:true}).innerText(),/999999999/);
  assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1));
  // Ignore abort intentionally in the fixture: serial protection must still discard it.
  await page.evaluate(()=>{auditFixture.delay=250;auditFixture.mode='success';});await page.getByRole('button',{name:'查看归档原文',exact:true}).click();await page.getByRole('button',{name:'切换可见',exact:true}).click();await page.waitForTimeout(350);assert.equal(await page.getByRole('region',{name:'归档原文',exact:true}).count(),0);
  await page.getByRole('button',{name:'切换可见',exact:true}).click();await page.getByText('查看详情',{exact:true}).click();await page.evaluate(()=>{auditFixture.delay=0;auditFixture.mode='corrupt';});await page.getByRole('button',{name:'查看归档原文',exact:true}).click();await page.getByText('归档核验失败',{exact:true}).waitFor();assert.equal(await page.getByRole('region',{name:'归档原文',exact:true}).count(),0);
  await page.evaluate(()=>{auditFixture.mode='denied';});await page.getByRole('button',{name:'查看归档原文',exact:true}).click();await page.getByText('权限已撤销',{exact:true}).waitFor();assert.equal(await page.getByRole('button',{name:'查看归档原文',exact:true}).count(),0);assert.deepEqual(errors,[]);results.push({business,mode,passed:true});await page.close();
 }console.log(JSON.stringify({archiveBrowser:'passed',cases:results}));}finally{await browser.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
