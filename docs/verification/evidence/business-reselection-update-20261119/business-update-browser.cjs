const {chromium}=require('playwright'), assert=require('node:assert/strict'), fs=require('node:fs');
(async()=>{
 const out='/tmp/business-update-browser';fs.mkdirSync(out,{recursive:true});
 const browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
 try{
  const page=await browser.newPage({viewport:{width:1366,height:900}}),errors=[],writes=[];
  page.on('pageerror',e=>errors.push(e.message));page.on('request',r=>{if(r.method()==='POST')writes.push(new URL(r.url()).pathname);});
  const origin='http://127.0.0.1:18080';await page.goto(origin+'/login');
  const button=page.getByRole('button',{name:'重新选择',exact:true});await button.waitFor();
  const before=await (await page.request.get(origin+'/api/v1/web/business')).json();assert.equal(before.business,'forward');assert.equal(before.version,'1');assert.equal(before.reselectable,true);
  for(const viewport of [{width:1366,height:900},{width:390,height:844}]){
   await page.setViewportSize(viewport);await page.screenshot({path:out+'/current-'+viewport.width+'.png',fullPage:true});
   await button.focus();await page.keyboard.press('Enter');await page.getByRole('radio',{name:'采集转发',exact:true}).waitFor();
   assert.equal(await page.locator('input[name="business"]').count(),3);
   assert.equal(await page.getByRole('radio',{name:'采集转发',exact:true}).isChecked(),true);
   for(const name of ['辅控系统','集控系统']){await page.getByRole('radio',{name,exact:true}).check();assert.equal(await page.getByRole('radio',{name,exact:true}).isChecked(),true);}
   assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),true);
   await page.screenshot({path:out+'/choices-'+viewport.width+'.png',fullPage:true});
   await page.getByRole('button',{name:'取消',exact:true}).click();await page.waitForFunction(()=>document.activeElement?.textContent==='重新选择');
  }
  assert.deepEqual(writes,[]);
  await page.setViewportSize({width:1366,height:900});await page.locator('#username').fill('admin');await page.locator('#password').fill('admin123');await page.locator('#login-button').click();
  await page.locator('#logout-button').waitFor();await page.screenshot({path:out+'/logged-in.png',fullPage:true});
  await page.locator('#logout-button').click();await button.waitFor();
  const me=await page.request.get(origin+'/api/v1/auth/me');assert.equal(me.status(),401);
  await page.reload();await button.waitFor();
  const after=await (await page.request.get(origin+'/api/v1/web/business')).json();assert.deepEqual(after,before);
  assert.deepEqual(writes,['/api/v1/auth/login','/api/v1/auth/logout']);assert.deepEqual(errors,[]);
  const result={passed:true,desktop:[1366,900],narrow:[390,844],choices:3,keyboardAndCancel:true,noHorizontalOverflow:true,businessUnchanged:true,adminLoginLogout:true,sessionRevoked:true,writes,errors};
  fs.writeFileSync(out+'/verification.json',JSON.stringify(result,null,2));console.log(JSON.stringify(result));
 }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
