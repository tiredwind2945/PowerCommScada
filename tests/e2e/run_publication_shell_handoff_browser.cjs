// Full production shell against an installer-created disposable Qt/MySQL instance.
// Optional scope-loss mode fails one read, never a command, after publication.
const fs=require('node:fs'),path=require('node:path'),os=require('node:os'),assert=require('node:assert/strict');
const {chromium}=require('playwright');
(async()=>{
 const [trialFile,out,mode]=process.argv.slice(2),trial=JSON.parse(fs.readFileSync(trialFile)),origin=`http://127.0.0.1:${trial.port}`;fs.mkdirSync(out,{recursive:true});
 assert.ok(trial.root.startsWith(path.join(os.tmpdir(),'pc-post-publication-'))&&trial.port!==18080,'only an owned disposable installation may be used');
 const browser=await chromium.launch({headless:true,executablePath:'/usr/bin/google-chrome',args:['--no-sandbox']});
 const page=await browser.newPage({viewport:{width:1366,height:900}}),errors=[],requests=[],contexts=[],tasks=[];
 page.on('pageerror',e=>errors.push(e.message));page.on('request',r=>{if(new URL(r.url()).pathname.startsWith('/api/'))requests.push({path:new URL(r.url()).pathname,method:r.method()});});
 page.on('response',async r=>{const p=new URL(r.url()).pathname;try{if(p==='/api/v1/web/context'){const v=await r.json();contexts.push({status:r.status(),authzVersion:v.authzVersion,modules:v.modules});}if(p==='/api/v1/publication-tasks'){const v=await r.json();tasks.push({status:r.status(),task:v.status,projectId:v.projectId,revisionId:v.revisionId});}}catch{}});
 let result,startedPublish=false,scopeFault=false;
 assert.ok(Number.isInteger(trial.devicePort)&&trial.devicePort>1024&&trial.devicePort!==2404,'an explicitly owned loopback fixture port is required');
 if(mode==='scope-loss')await page.route('**/api/v1/projects?*',async route=>{if(startedPublish&&!scopeFault&&new URL(page.url()).pathname==='/ops'){scopeFault=true;return route.fulfill({status:403,json:{schemaVersion:'1',code:'SCOPE_CHANGED',message:'隔离测试：发布后读取遇到范围变化'}});}return route.continue();});
 try{
  await page.goto(origin+'/login');await page.locator('#username').fill('admin');await page.locator('#password').fill('admin123');await page.locator('#login-button').click();
  await page.locator('#logout-button').waitFor({state:'attached',timeout:30000});
  if(new URL(page.url()).pathname==='/ops')await page.getByRole('button',{name:'工程配置',exact:true}).click();
  await page.waitForFunction(()=>[...document.querySelectorAll('button')].some(e=>['修改工程配置','保存并生效'].includes(e.textContent.trim())&&e.getClientRects().length));
  if(await page.getByRole('button',{name:'修改工程配置',exact:true}).isVisible())await page.getByRole('button',{name:'修改工程配置',exact:true}).click();
  if(await page.getByText('还没有采集通道',{exact:true}).isVisible()){
  await page.getByRole('button',{name:'添加采集通道',exact:true}).click({timeout:30000});
  const dialog=page.getByRole('dialog');await dialog.getByLabel(/装置 IP 地址/).fill('127.0.0.1');
  await dialog.getByLabel('装置 1 的点表',{exact:true}).setInputFiles({name:'isolated-publication.csv',mimeType:'text/csv',buffer:Buffer.from('pointId,name,typeId,ioa\nA,开关状态,1,1\n')});
  await dialog.getByRole('button',{name:'添加',exact:true}).click({timeout:30000});
  }
  await page.locator('.ps-channel-row-actions button[aria-label^="编辑"]').click();
  const connection=page.getByRole('dialog');await connection.getByText('高级设置',{exact:true}).click();await connection.getByRole('spinbutton',{name:/端口$/}).fill(String(trial.devicePort));await connection.getByRole('button',{name:'确定',exact:true}).click();
  startedPublish=true;await page.getByRole('button',{name:'保存并生效',exact:true}).click();
  await page.waitForFunction(()=>location.pathname==='/ops',{timeout:120000});
  await page.waitForTimeout(5000);
  const facts=await page.evaluate(()=>({url:location.href,view:[...document.querySelectorAll('[role="tab"][aria-selected="true"][id^="ops-tab-"]')].map(e=>e.id),message:document.getElementById('ops-screen-pane')?.innerText,pointText:document.getElementById('ops-data-pane')?.innerText}));
  result={...facts,scopeFault,errors,contexts,tasks,requests};
  await page.screenshot({path:path.join(out,'after-publication.png'),fullPage:true});
  fs.writeFileSync(path.join(out,'result.json'),JSON.stringify(result,null,2)+'\n');
  assert.deepEqual(facts.view,['ops-tab-realtime']);assert.deepEqual(errors,[]);assert.ok(tasks.some(t=>t.task==='completed'));assert.equal(requests.filter(r=>r.method==='POST'&&r.path==='/api/v1/publication-tasks/dispatch').length,1);
  console.log(JSON.stringify({passed:true,fullProductionShell:true,realBeastHttp:true,realPrivateMysql:true,contexts,view:facts.view}));
 }catch(error){await page.screenshot({path:path.join(out,'failure.png'),fullPage:true});fs.writeFileSync(path.join(out,'failure.json'),JSON.stringify({error:String(error),url:page.url(),text:await page.locator('body').innerText(),errors,contexts,tasks,requests},null,2)+'\n');throw error;}
 finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
