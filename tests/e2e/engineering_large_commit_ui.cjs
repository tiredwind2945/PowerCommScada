const assert=require('node:assert/strict'),path=require('node:path'),{chromium}=require('playwright');
(async()=>{
 const {createServer}=await import('../../web/node_modules/vite/dist/node/index.js');
 const server=await createServer({configFile:path.resolve('web/vite.config.mjs'),server:{host:'127.0.0.1',port:0}});let browser;
 try {
  await server.listen();browser=await chromium.launch({headless:true,executablePath:'/usr/bin/google-chrome',args:['--no-sandbox']});
  const page=await browser.newPage(),errors=[];page.on('pageerror',e=>errors.push(e.message));let posts=0;
  const now=new Date().toISOString(),sha='b'.repeat(64),prepared='c'.repeat(64);
  const task={schemaVersion:1,recordType:'engineeringStaging',projectId:'p',revisionId:'r',taskId:'t',inspectionId:'i',actorUserId:'u',inputSha256:'a'.repeat(64),setupRowVersion:'1',revisionRowVersion:'1',rowVersion:'5',state:'completed',fileIndex:80,afterSourceRow:0,afterPointId:'',rowCount:100000,counts:{added:100000,modified:0,unchanged:0,conflict:0,source_removed:0},generationEligible:false,createdAt:now,updatedAt:now,
   reviewPlan:{schemaVersion:1,taskRowVersion:'3',readyForGeneration:true,generationEligible:false,counts:{added:100000,modified:0,kept:0,deleted:0,unresolved:0},pointCount:100000,blockerCount:0,blockers:[],contentSha256:sha,createdAt:now},
   preparation:{schemaVersion:1,state:'completed',planTaskRowVersion:'3',planContentSha256:sha,sourceSha256:sha,preparedSha256:prepared,afterRow:100000,pointCount:100000,startedAt:now},
   verification:{schemaVersion:1,verifiedTaskRowVersion:'5',planTaskRowVersion:'3',rowCount:100000,pointCount:100000,draftCommitted:false,verifiedAt:now,sourceSha256:sha,preparedSha256:prepared,structureSha256:'d'.repeat(64),assignmentsSha256:'e'.repeat(64)}};
  await page.addInitScript(()=>localStorage.setItem('engineering-staging:u:p:r',JSON.stringify({taskId:'t'})));
  await page.route('**/api/**',async route=>{
   const req=route.request();if(req.method()==='POST'){
    assert(new URL(req.url()).pathname.endsWith('/staging/commit'));assert.equal(req.postDataJSON().expectedTaskRowVersion,'5');posts++;
    task.rowVersion='6';task.updatedAt=new Date().toISOString();task.commit={schemaVersion:1,taskRowVersion:'6',setupRowVersion:'2',revisionRowVersion:'2',preparedSha256:prepared,committedAt:task.updatedAt};
    return route.abort('failed');
   }
   await route.fulfill({status:200,contentType:'application/json',body:JSON.stringify({schemaVersion:'1',projectId:'p',task})});
  });
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}/tests/staging.html`);
  const commit=page.getByRole('button',{name:'提交工程草稿',exact:true});await commit.waitFor();assert.equal(await commit.isEnabled(),true);await commit.click();
  await page.getByRole('button',{name:'核查原暂存任务',exact:true}).waitFor();assert.equal(posts,1);
  await page.reload();await page.getByText(/原任务已提交工程草稿/).waitFor();await page.getByText(/本任务已提交草稿，修订版本 2/).waitFor();assert.equal(posts,1);assert.deepEqual(errors,[]);
  console.log('PASS 100000-point commit enabled, lost response recovered by original task, no duplicate POST');
 } finally {await browser?.close();await server.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
