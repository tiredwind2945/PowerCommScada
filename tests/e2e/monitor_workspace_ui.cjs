const assert=require('node:assert/strict');
const {chromium}=require('playwright');
(async()=>{
 const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_BIN||'/usr/bin/google-chrome',args:['--no-sandbox']});
 const page=await browser.newPage();
 let projects=[],catalogStatus=200,screenStatus=200,requested=[];
 await page.route('**/api/**',async route=>{
   const url=new URL(route.request().url()),project=url.searchParams.get('projectId');
   let status=200,body={};
   if(url.pathname.endsWith('/runtime/catalog/projects')){status=catalogStatus;body={schemaVersion:1,purpose:'equipment',projects:projects.map(id=>({projectId:id,name:id,status:'active',activeRevisionId:null})),nextAfterProjectId:null};}
   else if(url.pathname.endsWith('/equipment/catalog')){status=403;body={message:'无设备权限'};}
   else if(url.pathname.endsWith('/screens/published')){requested.push(project);status=screenStatus;body={schemaVersion:1,projectId:project,revisionId:'r',screens:[]};}
   else {status=404;body={message:'not found'};}
   await route.fulfill({status,contentType:'application/json',body:JSON.stringify(body)});
 });
 const origin=process.env.TEST_ORIGIN||'http://127.0.0.1:4179';
 projects=['one'];await page.goto(origin+'/tests/monitor-workspace.html');
 await page.getByRole('heading',{name:'尚无已发布画面'}).waitFor();
 assert(requested.includes('one'));assert.equal(await page.getByLabel('画面工程 ID').count(),0);assert.equal(await page.getByLabel('选择设备工程').count(),0);
 await page.evaluate(()=>window.setFixtureProject('two'));
 await page.waitForFunction(()=>document.querySelector('.sc-message')?.textContent.includes('尚无已发布画面'));
 await page.waitForTimeout(200);assert.equal(requested.at(-1),'two');
 projects=['one','two'];requested=[];await page.goto(origin+'/tests/monitor-workspace.html');await page.getByText('当前无法确定唯一工程，请联系管理员核查工程配置。').waitFor();assert.equal(requested.length,0);
 projects=[];await page.goto(origin+'/tests/monitor-workspace.html');await page.getByText('当前没有可用工程，请在配置与维护中建立工程。').waitFor();
 catalogStatus=403;await page.goto(origin+'/tests/monitor-workspace.html');await page.getByText('无权读取当前工程目录，请联系管理员。').waitFor();
 screenStatus=403;await page.goto(origin+'/tests/monitor-workspace.html?project=one');await page.getByRole('heading',{name:'画面暂不可用'}).waitFor();assert.equal(await page.getByText('尚无已发布画面').count(),0);
 await browser.close();console.log('PASS: singleton, multiple, empty and denied directory; independent screen permission and project change');
})().catch(error=>{console.error(error);process.exitCode=1;});
