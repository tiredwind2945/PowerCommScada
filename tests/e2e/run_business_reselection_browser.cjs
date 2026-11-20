#!/usr/bin/env node
// Production login shell with isolated HTTP fixtures; real backend is covered separately.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const http=require('node:http');
const {chromium}=require('playwright');
const root=path.resolve(__dirname,'../../web/dist/scada');
const artifacts=path.resolve(process.argv[2]||'/tmp/business-reselection-browser');
fs.mkdirSync(artifacts,{recursive:true});
const manifest=JSON.parse(fs.readFileSync(path.join(root,'web-build.json')));
const assets=new Map(manifest.assets.map(a=>[a.url,a]));
const server=http.createServer((req,res)=>{
  const pathname=new URL(req.url,'http://localhost').pathname;
  const name=manifest.documentRoutes.includes(pathname)?'/index.html':pathname;
  const asset=assets.get(name);if(!asset){res.writeHead(404);res.end();return;}
  res.writeHead(200,{'content-type':asset.mimeType});res.end(fs.readFileSync(path.join(root,name)));
});
(async()=>{
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  const origin=`http://127.0.0.1:${server.address().port}`;
  const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const errors=[],checks=[],dimensions=[];
  try{
    const page=await browser.newPage();page.on('pageerror',error=>errors.push(error.message));
    let current='forward',version=1,authenticated=false,configured=false,denied=false,badPassword=false,stale=false,readyReads=0;
    const writes=[],session={schemaVersion:'1',user:{userId:'admin',username:'admin',displayName:'管理员'},csrfToken:'fixture-csrf',authzVersion:'1'};
    const setting=()=>({schemaVersion:'1',state:'fixed',business:current,writable:false,reselectable:true,version:String(version),runtimeReady:readyReads--<=0});
    await page.route('**/api/**',async route=>{
      const req=route.request(),url=new URL(req.url());let status=200,body={schemaVersion:'1'};
      if(url.pathname==='/api/v1/web/host')body={schemaVersion:'1',webContractVersion:'1',hostKind:'scada',authKind:'sessionCookie'};
      else if(url.pathname==='/api/v1/web/business')body=setting();
      else if(url.pathname==='/api/v1/web/business/reselect'){
        const data=req.postDataJSON();writes.push(data);
        assert.equal(authenticated,true);assert.equal(req.headers()['x-csrf-token'],session.csrfToken);
        if(configured){status=409;body={code:'WEB_BUSINESS_CONFIGURED',message:'已有工程草稿或发布配置，不能重新选择业务；请登录当前业务继续使用'};}
        else if(denied){status=403;body={code:'WEB_BUSINESS_DENIED',message:'当前账号没有本实例的业务设置权限，请使用管理员账号'};}
        else if(stale||data.expectedVersion!==String(version)){status=409;body={code:'WEB_BUSINESS_FIXED',message:'业务设置已变化，请重新核验后选择；本次未覆盖当前设置'};}
        else{
          current=data.business;version++;readyReads=1;
          body={...setting(),operationId:data.operationId,operationBusiness:current,operationVersion:String(version)};
        }
      }else if(url.pathname==='/api/v1/auth/login'){
        if(badPassword){status=401;body={message:'账号或密码错误'};}else{authenticated=true;body=session;}
      }else if(url.pathname==='/api/v1/auth/logout'){authenticated=false;body={};}
      else if(url.pathname==='/api/v1/auth/me'){status=authenticated?200:401;body=authenticated?session:{message:'请先登录'};}
      else if(url.pathname==='/api/v1/web/context')body={schemaVersion:'1',hostKind:'scada',configAuthority:'scadaProject',authzVersion:'1',modules:manifest.modules,workspaces:[{id:'engineering',name:'工程配置',entryPath:'/engineering'}]};
      else if(url.pathname==='/api/v1/projects')body={schemaVersion:'1',projects:[],nextAfterProjectId:null};
      else {status=404;body={message:'隔离场景未提供此接口'};}
      await route.fulfill({status,contentType:'application/json',body:JSON.stringify(body)});
    });
    const login=async()=>{await page.locator('#password').fill('fixture-password');await page.locator('#login-button').click();};
    for(const viewport of [{width:1920,height:1080},{width:1366,height:768},{width:390,height:844}]){
      await page.setViewportSize(viewport);await page.goto(origin+'/login');
      const button=page.getByRole('button',{name:'重新选择',exact:true});await button.waitFor();
      await page.screenshot({path:path.join(artifacts,`current-${viewport.width}.png`),fullPage:true});
      await button.focus();await page.keyboard.press('Enter');
      await page.getByRole('radio',{name:'采集转发',exact:true}).waitFor();
      assert.equal(await page.locator('input[name="business"]').count(),3);
      await page.getByRole('radio',{name:'辅控系统',exact:true}).check();
      assert.equal(writes.length,0,'selecting an option must not save');
      assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),true);
      dimensions.push(await page.locator('.pc-login-reselect-note').evaluate(el=>({width:innerWidth,fontSize:getComputedStyle(el).fontSize,buttonHeight:el.querySelector('button').getBoundingClientRect().height})));
      await page.screenshot({path:path.join(artifacts,`reselect-${viewport.width}.png`),fullPage:true});
      if(viewport.width===1366){
        await page.evaluate(()=>document.documentElement.style.zoom='2');
        assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),true);
        await page.screenshot({path:path.join(artifacts,'reselect-css-200.png'),fullPage:true});
        await page.evaluate(()=>document.documentElement.style.zoom='');
      }
      await page.getByRole('button',{name:'取消',exact:true}).click();
      await button.waitFor();await page.waitForFunction(()=>document.activeElement?.textContent==='重新选择');
    }
    checks.push('1920/1366/390 and CSS 200% login and expanded choices, keyboard opening, cancel focus return, no horizontal overflow or writes before submit');
    for(const [target,label] of [['auxiliary','辅控系统'],['central','集控系统'],['forward','采集转发']]){
      await page.getByRole('button',{name:'重新选择',exact:true}).click();
      await page.getByRole('radio',{name:label,exact:true}).check();
      const previous=writes.length;await login();
      await page.locator('#logout-button').waitFor();
      assert.equal(current,target);assert.equal(writes.length,previous+1);
      await page.locator('#logout-button').click();await page.getByRole('button',{name:'重新选择',exact:true}).waitFor();
      assert.match(await page.locator('.pc-login-fixed-business').innerText(),new RegExp(label));
      await page.reload();await page.getByRole('button',{name:'重新选择',exact:true}).waitFor();
      assert.match(await page.locator('.pc-login-fixed-business').innerText(),new RegExp(label));
    }
    checks.push('forward → auxiliary → central → forward, one submission each, waits for runtime, persisted login label after logout/reload');
    for(const failure of ['password','permission','configured','stale']){
      badPassword=failure==='password';denied=failure==='permission';configured=failure==='configured';stale=failure==='stale';
      await page.getByRole('button',{name:'重新选择',exact:true}).click();await page.getByRole('radio',{name:'辅控系统',exact:true}).check();
      const previous=writes.length;await login();
      const pattern={password:/账号或密码错误/,permission:/没有本实例/,configured:/已有工程草稿/,stale:/业务设置已变化/}[failure];
      await page.waitForFunction(()=>!document.querySelector('#login-button').disabled);
      assert.match(await page.locator('#login-message').innerText(),pattern);
      assert.equal(current,'forward');assert.equal(writes.length,previous+(failure==='password'?0:1));
      assert.equal(authenticated,false,'failed selection must not leave an authenticated session to restore on reload');
      await page.getByRole('button',{name:'取消',exact:true}).click();
      await page.reload();await page.getByRole('button',{name:'重新选择',exact:true}).waitFor();
    }
    checks.push('wrong password makes no selection request; permission/configured/stale failures preserve current business and return to login');
    configured=denied=stale=badPassword=false;
    await login();await page.locator('#logout-button').waitFor();checks.push('ordinary login remains available after refused reselection');
    assert.deepEqual(errors,[]);
    fs.writeFileSync(path.join(artifacts,'verification.json'),JSON.stringify({passed:true,checks,dimensions,writes:writes.length},null,2));
    console.log(JSON.stringify({passed:true,checks}));
  }finally{await browser.close();await new Promise(resolve=>server.close(resolve));}
})().catch(error=>{console.error(error);server.close();process.exitCode=1;});
