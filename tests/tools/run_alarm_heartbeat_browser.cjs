const {chromium}=require('playwright');const assert=require('node:assert/strict');
(async()=>{const browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});try{
 const page=await browser.newPage({viewport:{width:1400,height:1000}});const errors=[];page.on('pageerror',e=>errors.push(e.message));
 await page.goto(process.argv[2]);await page.getByRole('button',{name:'新建规则',exact:true}).click();
 for(const [label,value] of [['规则 ID','heartbeat'],['逻辑点 ID','heart-point'],['负责节点 ID','node'],['采集通道 ID','channel'],['输入绑定 ID','heart-binding']])await page.getByLabel(label,{exact:true}).fill(value);
 await page.locator('label').filter({has:page.locator('span').filter({hasText:/^条件$/})}).locator('select').selectOption('heartbeatTimeout');
 await page.getByText('仅绑定已确认会周期上送的专用单点心跳，超时时间应大于上送周期。普通变位遥信不能使用；首次实时心跳前、失联或坏品质时仅显示不确定。',{exact:true}).waitFor();
 assert.equal(await page.getByLabel('恢复延时（毫秒）',{exact:true}).count(),0);
 await page.getByLabel('心跳超时（毫秒）',{exact:true}).fill('99');
 await page.getByRole('button',{name:'保存草稿',exact:true}).click();await page.getByText('专用心跳超时须为100～86400000毫秒，恢复延时须为0。',{exact:true}).waitFor();
 await page.getByLabel('心跳超时（毫秒）',{exact:true}).fill('1000');
 const saving=page.waitForRequest(r=>r.method()==='PUT'&&r.url().endsWith('/api/v1/alarms/draft'));
 await page.getByRole('button',{name:'保存草稿',exact:true}).click();const payload=(await saving).postDataJSON();
 assert.equal(payload.rule.schemaVersion,4);assert.equal(payload.rule.kind,'heartbeatTimeout');assert.equal(payload.rule.activationDelayMillis,1000);assert.equal(payload.rule.recoveryDelayMillis,0);
 await page.getByRole('button',{name:'查看 / 编辑',exact:true}).click();
 assert.equal(await page.getByLabel('心跳超时（毫秒）',{exact:true}).inputValue(),'1000');
 await page.screenshot({path:'/tmp/alarm-heartbeat-editor.png',fullPage:true});assert.deepEqual(errors,[]);
 console.log('PASS: explicit heartbeat selection, explanation, bounds, v4 save and reload');
 }finally{await browser.close();}})().catch(e=>{console.error(e);process.exit(1);});
