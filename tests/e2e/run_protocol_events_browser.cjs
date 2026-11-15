const assert=require('node:assert/strict');const path=require('node:path');const fs=require('node:fs');
const {chromium}=require(require.resolve('playwright',{paths:[path.resolve(__dirname)]}));
(async()=>{const origin=process.argv[2]||'http://127.0.0.1:18205';assert.match(origin,/^http:\/\/(127\.0\.0\.1|localhost):\d+$/);const output=process.argv[3];if(output)fs.mkdirSync(output,{recursive:true});
 const browser=await chromium.launch({headless:true,executablePath:'/usr/bin/google-chrome',args:['--no-sandbox']});const results=[];
 try{for(const business of ['forward','auxiliary','central'])for(const mode of ['desktop','medium','narrow','zoom']){
  const page=await browser.newPage({viewport:mode==='narrow'?{width:390,height:844}:mode==='medium'?{width:1366,height:768}:{width:1920,height:1080}});const errors=[];page.on('pageerror',e=>errors.push(e.message));
  await page.goto(origin+'/protocol-events/');await page.getByLabel('业务',{exact:true}).selectOption(business);if(mode==='zoom')await page.addStyleTag({content:':root{zoom:2}'});
  await page.getByText('查看详情',{exact:true}).click();await page.getByRole('button',{name:'查看同次运行关联',exact:true}).click();const timeline=page.getByRole('region',{name:'协议故障关联',exact:true});await timeline.waitFor();
  assert.equal(await timeline.locator('li').count(),5);const phases=await timeline.locator('li').allTextContents();assert.match(phases[0],/连接中/);assert.match(phases[2],/连接断开/);assert.match(phases[4],/运行中/);assert.match(await timeline.innerText(),/不代表根因已关闭/);
  const query=await page.evaluate(()=>protocolFixture.queries.at(-1));assert.equal(query.moduleId,'integration.forward.protocol');assert.equal(query.configRevision,'rev-1');assert.ok(query.sourceId&&!query.action&&!query.outcome&&!query.fromUtc&&!query.untilUtc);assert.deepEqual(await page.locator('input[type=datetime-local]').evaluateAll(nodes=>nodes.map(n=>n.value)),['','']);
  const control=await page.getByRole('button',{name:'查询',exact:true}).evaluate(n=>({height:parseFloat(getComputedStyle(n).height),size:parseFloat(getComputedStyle(n).fontSize)}));assert.equal(control.height,34);assert.equal(control.size,13);
  assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1));
  if(output&&business==='forward')await page.screenshot({path:path.join(output,mode+'.png'),fullPage:true});
  // Fixture deliberately ignores abort: hidden/changed scope must discard the late result.
  await page.evaluate(()=>protocolFixture.delay=200);await page.getByRole('button',{name:'查询',exact:true}).click();await page.getByRole('button',{name:'切换可见',exact:true}).click();await page.waitForTimeout(300);assert.equal(await timeline.count(),0);
  await page.evaluate(()=>{protocolFixture.delay=0;protocolFixture.denied=true;});await page.getByRole('button',{name:'切换可见',exact:true}).click();await page.getByText('读取权限已撤销',{exact:true}).waitFor();assert.equal(await timeline.count(),0);assert.deepEqual(errors,[]);results.push({business,mode,passed:true});await page.close();
 }console.log(JSON.stringify({protocolBrowser:'passed',cases:results}));}finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
