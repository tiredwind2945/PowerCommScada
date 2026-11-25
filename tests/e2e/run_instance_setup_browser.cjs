const {chromium}=require('playwright');
const {spawn,spawnSync}=require('node:child_process');
const fs=require('node:fs'),path=require('node:path'),os=require('node:os'),net=require('node:net');
const assert=require('node:assert/strict');
const binary=path.resolve(process.argv[2]);
const evidence=path.resolve(process.argv[3]);fs.mkdirSync(evidence,{recursive:true});
const delay=ms=>new Promise(resolve=>setTimeout(resolve,ms));
async function port(){const s=net.createServer();await new Promise(resolve=>s.listen(0,'127.0.0.1',resolve));const p=s.address().port;await new Promise(resolve=>s.close(resolve));return p;}
async function wait(fn){for(let i=0;i<100;i++){try{if(await fn())return;}catch{}await delay(100);}throw Error('instance startup timed out');}
(async()=>{
  const root=fs.mkdtempSync(path.join(os.tmpdir(),'instance-browser-'));
  let processHandle,browser,page;const errors=[];
  try{
    const data=path.join(root,'data');fs.mkdirSync(data,{mode:0o700});const number=await port(),origin=`http://127.0.0.1:${number}`;
    const args=['--instance','--data-dir',data,'--origin',origin,'--port',String(number)];
    assert.equal(spawnSync(binary,[...args,'--initialize-instance','--initialize-only'],{encoding:'utf8'}).status,0);
    const log=fs.openSync(path.join(evidence,'browser-runtime.log'),'w');
    processHandle=spawn(binary,args,{stdio:['ignore',log,log]});fs.closeSync(log);
    await wait(async()=> (await fetch(origin+'/api/v1/instance')).ok);
    browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome',args:['--no-sandbox','--disable-dev-shm-usage']});
    page=await browser.newPage({viewport:{width:1366,height:900}});page.on('pageerror',error=>errors.push(String(error)));
    await page.goto(origin);await page.locator('#login-title').waitFor();
    assert.equal(await page.locator('#login-title').innerText(),'登录平台');
    assert.equal(await page.locator('#username').count(),1);
    assert.equal(await page.locator('.pc-showcase-carousel').count(),1);
    assert.equal(await page.getByRole('radio').count(),3);
    assert.equal(await page.locator('input[name="business"]:checked').count(),0);
    await page.screenshot({path:path.join(evidence,'setup-1366.png'),fullPage:true});
    await page.setViewportSize({width:390,height:844});
    assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),true);
    await page.screenshot({path:path.join(evidence,'setup-390.png'),fullPage:true});
    await page.getByRole('radio',{name:'辅控系统',exact:true}).check();
    assert.equal((await (await fetch(origin+'/api/v1/instance')).json()).business,null);
    await page.reload();assert.equal(await page.locator('input[name="business"]:checked').count(),0);
    await page.getByRole('radio',{name:'采集转发',exact:true}).check();
    await page.locator('#username').fill('admin');await page.locator('#password').fill('admin123');
    const configuration=page.waitForResponse(response=>new URL(response.url()).pathname==='/api/forward-local/v1/directory');
    await page.locator('#login-button').click();
    await page.locator('#logout-button').waitFor({timeout:30000});
    assert.equal((await configuration).status(),200);
    assert.equal(new URL(page.url()).pathname,'/engineering');
    assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),true);
    await page.screenshot({path:path.join(evidence,'forward-390.png'),fullPage:true});
    assert.deepEqual(errors,[]);
    fs.writeFileSync(path.join(evidence,'browser-result.json'),JSON.stringify({passed:true,viewports:[1366,390],originalLoginPage:true,selectionBeforeAuthentication:true,singleSubmitToWorkspace:true,localForwardEntry:true,pageErrors:errors},null,2));
    console.log('instance selection and local forward entry passed at 1366/390');
  }catch(error){
    if(page){await page.screenshot({path:path.join(evidence,'failure.png'),fullPage:true});
      fs.writeFileSync(path.join(evidence,'failure.json'),JSON.stringify({url:page.url(),text:await page.locator('body').innerText(),errors},null,2));}
    throw error;
  }finally{
    await browser?.close();
    if(processHandle&&processHandle.exitCode===null){processHandle.kill('SIGTERM');await wait(()=>processHandle.exitCode!==null);}
    fs.rmSync(root,{recursive:true,force:true});
  }
})().catch(error=>{console.error(error);process.exitCode=1;});
