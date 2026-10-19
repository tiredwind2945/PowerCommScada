const {chromium}=require('playwright');const assert=require('node:assert/strict');
(async()=>{const browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});try{
 const page=await browser.newPage({viewport:{width:1400,height:1000}}),errors=[];page.on('pageerror',e=>errors.push(e.message));
 await page.goto(process.argv[2]);await page.getByRole('button',{name:'规则检修 / 解除',exact:true}).click();
 await page.getByLabel('操作原因',{exact:true}).fill('现场计划检修');
 const sent=page.waitForRequest(r=>r.url().endsWith('/api/v2/alarms/shelve'));
 await page.getByRole('button',{name:'提交搁置操作',exact:true}).click();const body=(await sent).postDataJSON();assert.equal(body.schemaVersion,2);assert.equal(body.scope,'rule');assert.equal(body.occurrenceId,'alarm-1');
 await page.getByText('规则检修抑制已设置，期限内覆盖新发生；继续记录并允许确认，不补发历史联动。',{exact:true}).waitFor();
 assert.match(await page.locator('#alarm-current-state-rows').innerText(),/活动 · 未确认 · 规则检修抑制/);
 await page.screenshot({path:'/tmp/alarm-maintenance.png',fullPage:true});
 await page.getByRole('button',{name:'规则检修 / 解除',exact:true}).click();await page.getByLabel('操作原因',{exact:true}).fill('检修完成');
 await page.getByRole('button',{name:'提交搁置操作',exact:true}).click();await page.getByText('规则检修抑制已解除，不补发历史联动。',{exact:true}).waitFor();
 assert.match(await page.locator('#alarm-current-state-rows').innerText(),/活动 · 未确认/);assert.deepEqual(errors,[]);console.log('PASS: rule maintenance preview, v2 scoped request, visible state and explicit release');
}finally{await browser.close();}})().catch(e=>{console.error(e);process.exit(1);});
