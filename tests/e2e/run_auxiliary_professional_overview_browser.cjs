// Native formal runtime + production projection, in-memory data only. No product API calls.
const {chromium}=require('playwright'),assert=require('node:assert/strict'),path=require('node:path'),fs=require('node:fs');
(async()=>{
  const repository=path.resolve(__dirname,'../..'),artifactDir=path.resolve(process.argv[2]||path.join(repository,'runtime/professional-overview-browser'));
  fs.mkdirSync(artifactDir,{recursive:true,mode:0o700});
  const {createServer}=await import(path.join(repository,'web/node_modules/vite/dist/node/index.js'));
  const server=await createServer({root:path.join(repository,'web'),configFile:path.join(repository,'web/vite.config.mjs'),server:{host:'127.0.0.1',port:0,fs:{allow:[repository]}}});
  let browser,page;const errors=[],evidence={scope:'in-memory-native-runtime',checks:[]};
  try{
    await server.listen();const origin='http://127.0.0.1:'+server.httpServer.address().port;
    browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
    page=await browser.newPage({viewport:{width:1440,height:1100}});page.on('pageerror',error=>errors.push(error.message));
    page.on('request',request=>{assert.ok(!new URL(request.url()).pathname.startsWith('/api/'),'Fixture does not call a product API');});
    for(const name of ['auxiliary-professional-overview','auxiliary-topology']){
      await page.goto(origin+'/tests/'+name+'.html');await page.waitForFunction(()=>document.querySelector('#result').dataset.passed!==undefined);
      const result=await page.locator('#result').textContent();assert.equal(await page.locator('#result').getAttribute('data-passed'),'true',result);
      evidence.checks.push({name,result});await page.screenshot({path:path.join(artifactDir,name+'.png'),fullPage:true});console.log(result);
    }
    assert.deepEqual(errors,[]);fs.writeFileSync(path.join(artifactDir,'evidence.json'),JSON.stringify(evidence,null,2)+'\n');
  }catch(error){if(page)await page.screenshot({path:path.join(artifactDir,'failure.png'),fullPage:true});throw error;}
  finally{if(browser)await browser.close();await server.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
