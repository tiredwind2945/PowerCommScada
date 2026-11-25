const fs=require('node:fs'),path=require('node:path'),crypto=require('node:crypto');
const assert=require('node:assert/strict');const {chromium}=require('playwright');
(async()=>{
 const origin='http://127.0.0.1:18080',out='/tmp/powercomm-reuse-stage1-update/browser';fs.mkdirSync(out,{recursive:true});
 const info=JSON.parse(fs.readFileSync('/home/epacs/Code/powercommscada/.build/blank-review-20261124/web/scada/web-build.json'));
 const assets=[];
 for(const asset of info.assets){const r=await fetch(origin+asset.url);assert.equal(r.status,200,asset.url);let body=Buffer.from(await r.arrayBuffer());if(asset.url==='/index.html')body=Buffer.from(body.toString().replace(/<meta name="powercomm-profile" content="[^"]*">/g,''));const digest=crypto.createHash('sha256').update(body).digest('hex');assert.equal(digest,asset.sha256,asset.url);assets.push({url:asset.url,sha256:digest});}
 fs.writeFileSync(path.join(out,'served-assets.json'),JSON.stringify(assets,null,2));
 const browser=await chromium.launch({headless:true,executablePath:'/usr/bin/google-chrome',args:['--no-sandbox','--disable-dev-shm-usage']});let page,loggedIn=false;const errors=[],writes=[];
 try{
  page=await browser.newPage({viewport:{width:1366,height:900}});page.on('pageerror',e=>errors.push(e.message));page.on('request',r=>{if(!['GET','HEAD'].includes(r.method()))writes.push([r.method(),new URL(r.url()).pathname]);});
  await page.goto(origin);await page.locator('#login-title').waitFor();assert.match(await page.locator('body').innerText(),/辅控/);await page.screenshot({path:path.join(out,'login-1366.jpg'),fullPage:true});
  await page.locator('#username').fill('admin');await page.locator('#password').fill('admin123');await page.locator('#login-button').click();await page.locator('#logout-button').waitFor({timeout:30000});loggedIn=true;
  await page.waitForURL('**/engineering');await page.screenshot({path:path.join(out,'auxiliary-1366.jpg'),fullPage:true});
  await page.setViewportSize({width:390,height:844});await page.screenshot({path:path.join(out,'auxiliary-390.jpg'),fullPage:true});assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),true);
  await page.locator('#logout-button').click();loggedIn=false;await page.locator('#login-title').waitFor();await page.screenshot({path:path.join(out,'login-390.jpg'),fullPage:true});
  assert.deepEqual(errors,[]);assert.ok(writes.every(([,url])=>['/api/v1/auth/login','/api/v1/auth/logout'].includes(url)),JSON.stringify(writes));
  const result={passed:true,origin,assetsVerified:assets.length,business:'auxiliary',viewports:[1366,390],loginAndLogout:true,configurationWrites:0,pageErrors:errors};fs.writeFileSync(path.join(out,'result.json'),JSON.stringify(result,null,2));console.log(JSON.stringify(result));
 }catch(error){if(page)await page.screenshot({path:path.join(out,'failure.jpg'),fullPage:true}).catch(()=>{});throw error;}
 finally{if(loggedIn&&page)await page.locator('#logout-button').click().catch(()=>{});await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
