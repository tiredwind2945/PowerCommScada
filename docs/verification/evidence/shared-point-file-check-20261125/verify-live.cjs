const fs=require('node:fs'),path=require('node:path'),crypto=require('node:crypto');
const assert=require('node:assert/strict');const {chromium}=require('playwright');
(async()=>{
 const origin='http://127.0.0.1:18080',out='/tmp/powercomm-shared-point-check-update/browser';fs.mkdirSync(out,{recursive:true});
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
  const checks=await page.evaluate(async()=>{
   const me=await fetch('/api/v1/auth/me').then(r=>r.json()),listing=await fetch('/api/v1/projects').then(r=>r.json());
   const projects=listing.projects||listing.items;const project=projects?.[0];if(!project?.projectId||!me.csrfToken)throw Error('No project or CSRF token');
   const result=[];
   for(const [name,text,valid] of [['valid.csv','name,typeId,ioa\nSwitch,1,1\nVoltage,13,2\n',true],['invalid.csv','name,typeId\nSwitch,1\nBroken,invalid\n',false]]){
    const bytes=new TextEncoder().encode(text),digest=await crypto.subtle.digest('SHA-256',bytes),sha256=[...new Uint8Array(digest)].map(n=>n.toString(16).padStart(2,'0')).join('');
    const file={fileId:'verification-file',name,format:'csv',contentBase64:btoa(text),sha256,sheetName:'',headerRow:1,mapping:{},defaults:{},autoRecognize:true,ioaStart:1};
    const response=await fetch('/api/v1/engineering/check-point-file?'+new URLSearchParams({projectId:project.projectId}),{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':me.csrfToken},body:JSON.stringify({schemaVersion:'1',projectId:project.projectId,channelId:'verification-channel',file})});
    const body=await response.json();if(response.status!==200||body.valid!==valid||body.sha256!==sha256||body.generationEligible!==false||!Array.isArray(body.warnings)||!body.files[0]?.headers.length||(!valid&&!body.issues.some(i=>i.row===3)))throw Error('Live point check mismatch');
    result.push({name,valid:body.valid,issueCount:body.issueCount,rows:body.issues.map(i=>i.row),generationEligible:body.generationEligible});
   }
   return result;
  });
  await page.setViewportSize({width:390,height:844});await page.screenshot({path:path.join(out,'auxiliary-390.jpg'),fullPage:true});assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),true);
  await page.locator('#logout-button').click();loggedIn=false;await page.locator('#login-title').waitFor();await page.screenshot({path:path.join(out,'login-390.jpg'),fullPage:true});
  assert.deepEqual(errors,[]);assert.ok(writes.every(([,url])=>['/api/v1/auth/login','/api/v1/auth/logout','/api/v1/engineering/check-point-file'].includes(url)),JSON.stringify(writes));
  const result={passed:true,origin,assetsVerified:assets.length,business:'auxiliary',viewports:[1366,390],loginAndLogout:true,configurationWrites:0,liveFileChecks:checks,pageErrors:errors};fs.writeFileSync(path.join(out,'result.json'),JSON.stringify(result,null,2));console.log(JSON.stringify(result));
 }catch(error){if(page)await page.screenshot({path:path.join(out,'failure.jpg'),fullPage:true}).catch(()=>{});throw error;}
 finally{if(loggedIn&&page)await page.locator('#logout-button').click().catch(()=>{});await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
