const assert=require('node:assert/strict');
const path=require('node:path');
const {chromium}=require('playwright');
(async()=>{
 const {createServer}=await import('../../web/node_modules/vite/dist/node/index.js');
 const server=await createServer({configFile:path.resolve('web/vite.config.mjs'),server:{host:'127.0.0.1',port:0}});
 let browser;
 try{
  await server.listen();
  let setup={schemaVersion:1,projectId:'project-1',scheme:'central',sources:[],drawings:[],resolutions:{},generatedTemplateVersion:null};
  let version=1,unknown=false;const calls=[],errors=[];
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_BIN||'/usr/bin/google-chrome',args:['--no-sandbox']});
  const page=await browser.newPage();page.on('pageerror',e=>errors.push(String(e)));
  await page.route('**/api/**',async route=>{
   const req=route.request(),url=new URL(req.url());calls.push({path:url.pathname,method:req.method()});
   let body,status=200;
   if(url.pathname==='/api/v1/engineering/setup'&&req.method()==='GET')body={schemaVersion:'1',projectId:'project-1',revisionId:'draft-1',projectName:'两站集控资料测试',projectStatus:'pending_activation',activeRevisionId:null,revisionRowVersion:String(version),setupRowVersion:String(version),setup,nodeIds:['node-1'],pointCount:0,channelCount:0,screenCount:0,generationCurrent:false,generationInputCurrent:false,canGenerate:true,cadConversionEnabled:false};
   else if(url.pathname==='/api/v1/engineering/setup'&&req.method()==='POST'){
    const data=req.postDataJSON();assert.equal(data.expectedSetupRowVersion,String(version));assert.equal(data.expectedRevisionRowVersion,String(version));
    if(unknown){status=503;body={message:'保存连接中断'};}
    else{
     setup={...data.setup,generatedTemplateVersion:null};assert.equal(setup.sources.length,80);
     for(const source of setup.sources)for(const file of source.files){if(file.contentBase64){file.size=Buffer.from(file.contentBase64,'base64').length;delete file.contentBase64;}}
     ++version;body={schemaVersion:'1',projectId:'project-1',revisionId:'draft-1',operationId:data.operationId,action:'save',setupRowVersion:String(version),revisionRowVersion:String(version),replayed:false};
    }
   }else if(url.pathname==='/api/v1/engineering/operation'){status=404;body={message:'尚不能核验原操作'};}
   else{status=404;body={message:'不支持的测试请求'};}
   await route.fulfill({status,contentType:'application/json',body:JSON.stringify(body)});
  });
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}/tests/central-input.html`);
  await page.getByRole('button',{name:'保存资料',exact:true}).waitFor();
  const files=Array.from({length:80},(_,i)=>({name:`device-${i}.csv`,mimeType:'text/csv',buffer:Buffer.from('sourcePointId,name,type,ioa,typeId\np1,Signal,single_point,1,1\n')}));
  await page.locator('input[type="file"][accept*=".csv"]').first().setInputFiles(files);
  await page.getByRole('button',{name:'保存资料',exact:true}).click();
  await page.getByText('集控资料已保存，可重新打开继续配置。尚未生成点位或发布。',{exact:true}).waitFor();
  assert.equal(setup.sources.length,80);assert.equal(calls.filter(c=>c.method==='POST').length,1);
  await page.reload();await page.getByRole('button',{name:'保存资料',exact:true}).waitFor();
  assert.equal(await page.getByText('device-79.csv',{exact:false}).count()>0,true);
  unknown=true;await page.getByRole('button',{name:'保存资料',exact:true}).click();
  await page.getByText(/保存结果待核验/).waitFor();
  assert.equal(await page.getByRole('button',{name:'保存资料',exact:true}).isDisabled(),true);
  assert.equal(calls.some(c=>/plan|generate|publish/.test(c.path)),false);
  assert.equal(calls.filter(c=>c.method==='POST').length,2);assert.deepEqual(errors,[]);
  console.log('PASS: 80 files accepted, input-only save, reload, no generation/publication and unknown-result lock');
 }finally{if(browser)await browser.close();await server.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
