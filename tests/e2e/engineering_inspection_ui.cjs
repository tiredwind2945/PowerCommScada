const assert=require('node:assert/strict');const path=require('node:path');const {chromium}=require('playwright');
(async()=>{
 const {createServer}=await import('../../web/node_modules/vite/dist/node/index.js');
 const server=await createServer({configFile:path.resolve('web/vite.config.mjs'),server:{host:'127.0.0.1',port:0}});let browser;
 try{
  await server.listen();browser=await chromium.launch({headless:true,executablePath:'/usr/bin/google-chrome',args:['--no-sandbox']});const page=await browser.newPage();
  const errors=[],calls=[];let task,release,lose=false,deny=false,holdLast=false;page.on('pageerror',e=>errors.push(e.message));
  await page.route('**/api/**',async route=>{
   const req=route.request(),url=new URL(req.url());calls.push(url.pathname);let status=200;
   if(deny)return route.fulfill({status:403,contentType:'application/json',body:JSON.stringify({message:'权限已撤销'})});
   if(req.method()==='POST'){
    const body=req.postDataJSON();
    if(url.pathname.endsWith('/start'))task={schemaVersion:1,recordType:'engineeringInspection',projectId:'project-1',revisionId:'draft-1',taskId:body.taskId,actorUserId:'fixture',inputSha256:'a'.repeat(64),setupRowVersion:body.expectedSetupRowVersion,revisionRowVersion:body.expectedRevisionRowVersion,rowVersion:'1',state:'pending',totalFiles:3,reports:[],rowCount:0,errorCount:0,generationEligible:false,validation:{profile:'iec104-input-v1',completed:false}};
    else if(url.pathname.endsWith('/step')){
     assert.equal(body.expectedTaskRowVersion,task.rowVersion);
     if(!task.reports.length||(holdLast&&task.reports.length===2))await new Promise(resolve=>{release=resolve;});
     if(task.reports.length===task.totalFiles){task.validation.completed=true;task.state='completed';task.errorCount=1;task.reports[2].errorCount=1;task.reports[2].issues=[{code:'SOURCE_DUPLICATE',row:2,message:'源点编码重复，首处 f-0:2'}];}
     else {const i=task.reports.length;task.reports.push({channelId:`c-${i}`,fileId:`f-${i}`,name:`file-${i}.csv`,complete:true,rows:1250,errorCount:0,excludedRows:0,issues:[]});task.rowCount+=1250;}
     task.rowVersion=String(Number(task.rowVersion)+1);
     if(lose){lose=false;status=503;}
    }else if(url.pathname.endsWith('/cancel')){task.state='cancelled';task.rowVersion=String(Number(task.rowVersion)+1);}
    else throw Error('unexpected API');
   }
   await route.fulfill({status,contentType:'application/json',body:JSON.stringify(status===200?{schemaVersion:'1',projectId:'project-1',task}:{message:'连接中断，结果未知'})});
  });
  const address=`http://127.0.0.1:${server.httpServer.address().port}/tests/inspection.html`;await page.goto(address);
  await page.getByRole('button',{name:'开始分批检查',exact:true}).click();
  for(let i=0;i<100&&!release;i++)await page.waitForTimeout(10);assert(release);
  await page.getByRole('button',{name:'暂停检查',exact:true}).click();release();release=null;
  await page.getByText('已暂停，可稍后继续。',{exact:true}).waitFor();assert.equal(task.reports.length,1);
  const priorId=task.taskId;await page.reload();await page.getByText('已读取原任务进度，点击继续检查可推进。',{exact:true}).waitFor();
  assert.equal(task.taskId,priorId);assert.equal(task.reports.length,1);lose=true;
  await page.getByRole('button',{name:'继续检查',exact:true}).click();await page.getByText(/连接中断，结果未知/).waitFor();
  assert.equal(task.reports.length,2);assert(await page.getByRole('button',{name:'继续检查',exact:true}).isDisabled());
  await page.getByRole('button',{name:'核查原任务',exact:true}).click();await page.getByText(/已检查 2\/3 份/).waitFor();
  holdLast=true;await page.getByRole('button',{name:'继续检查',exact:true}).click();
  for(let i=0;i<100&&!release;i++)await page.waitForTimeout(10);assert(release);
  await page.getByRole('button',{name:'暂停检查',exact:true}).click();release();release=null;holdLast=false;
  await page.getByText('已暂停，可稍后继续。',{exact:true}).waitFor();
  await page.getByText('表格结构检查已结束，等待104输入检查。',{exact:true}).waitFor();
  await page.reload();await page.getByText('已读取原任务进度，点击继续检查可推进。',{exact:true}).waitFor();
  assert.equal(task.validation.completed,false);lose=true;
  await page.getByRole('button',{name:'继续检查',exact:true}).click();await page.getByText(/连接中断，结果未知/).waitFor();
  assert.equal(task.validation.completed,true);assert.equal(task.rowVersion,'5');
  await page.getByRole('button',{name:'核查原任务',exact:true}).click();await page.getByText('104输入检查已结束，请核对问题列表。',{exact:true}).waitFor();
  await page.getByText('file-2.csv：1 条问题，0 行在设置范围外',{exact:true}).click();await page.getByText(/源点编码重复，首处 f-0:2/).waitFor();
  assert.equal(calls.filter(p=>p.endsWith('/start')).length,1);assert.equal(calls.filter(p=>p.endsWith('/step')).length,4);
  delete task.validation;task.rowVersion='4';await page.getByRole('button',{name:'核查原任务',exact:true}).click();await page.getByText(/历史任务仅检查表格结构/).waitFor();
  await page.getByRole('button',{name:'开始分批检查',exact:true}).click();for(let i=0;i<100&&!release;i++)await page.waitForTimeout(10);assert(release);
  await page.getByRole('button',{name:'暂停检查',exact:true}).click();release();await page.getByText('已暂停，可稍后继续。',{exact:true}).waitFor();
  await page.getByRole('button',{name:'模拟资料换版'}).click();assert(await page.getByRole('button',{name:'继续检查',exact:true}).isDisabled());
  await page.getByRole('button',{name:'取消检查任务'}).click();await page.getByText('检查任务已取消，资料保持已保存。',{exact:true}).waitFor();
  deny=true;await page.getByRole('button',{name:'核查原任务',exact:true}).click();await page.getByText(/权限已撤销/).waitFor();assert.equal(await page.getByText(/已检查 \d/).count(),0);
  assert.deepEqual(errors,[]);console.log('PASS: structural and semantic checkpoints, refresh before semantic phase, lost semantic receipt reconciliation, duplicate location, legacy task distinction, stale version, cancellation and revocation');
 }finally{if(browser)await browser.close();await server.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
