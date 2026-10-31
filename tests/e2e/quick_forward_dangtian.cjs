"use strict";
// Actual service, disposable MySQL and the real workbook. No device connection or publication.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const net=require('node:net');
const tls=require('node:tls');
const {spawn}=require('node:child_process');
const {randomBytes,createHash}=require('node:crypto');
const {chromium}=require('playwright');

async function main(){
  assert.ok(process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE?.startsWith('powercommscada_loop_'));
  assert.equal(process.env.POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION,'1');
  const workbook='/home/epacs/Code/powercommframework/tests/data/stations/荡田变/荡田站信息量表0120.xlsx';
  const original=fs.readFileSync(workbook),password=randomBytes(24).toString('base64url');
  let info,fixture,browser;const sockets=new Set();
  const proxy=tls.createServer(socket=>{if(!info)return socket.destroy();const upstream=net.connect(info.httpPort,'127.0.0.1');for(const s of [socket,upstream]){sockets.add(s);s.on('error',()=>{socket.destroy();upstream.destroy();});s.on('close',()=>sockets.delete(s));}socket.pipe(upstream).pipe(socket);});
  proxy.on('tlsClientError',()=>{});
  await new Promise(resolve=>proxy.listen(0,'127.0.0.1',resolve));
  const origin=`https://127.0.0.1:${proxy.address().port}`;
  const control=async action=>fetch(`http://127.0.0.1:${info.controlPort}/control`,{method:'POST',headers:{'X-Test-Token':info.controlToken,'Content-Type':'application/json'},body:JSON.stringify({action}),signal:AbortSignal.timeout(15000)});
  try{
    fixture=spawn(process.argv[2],[],{env:{...process.env,POWERCOMMSCADA_LOOP_ORIGIN:origin,POWERCOMMSCADA_LOOP_BOOTSTRAP_PASSWORD:password},stdio:['ignore','pipe','pipe']});
    let errors='';fixture.stderr.on('data',data=>{errors=(errors+data).slice(-3000);});
    info=await new Promise((resolve,reject)=>{let out='';const timer=setTimeout(()=>reject(Error('fixture startup timeout')),180000);fixture.once('exit',code=>{clearTimeout(timer);reject(Error(`fixture exited ${code}: ${errors}`));});fixture.stdout.on('data',data=>{out+=data;const end=out.indexOf('\n');if(end>=0){clearTimeout(timer);try{resolve(JSON.parse(out.slice(0,end)));}catch(e){reject(e);}}});});
    let ready=false;for(let i=0;i<100&&!ready;i++){try{ready=(await fetch(`http://127.0.0.1:${info.httpPort}/api/v1/health`,{signal:AbortSignal.timeout(1000)})).status===200;}catch{}if(!ready)await new Promise(resolve=>setTimeout(resolve,200));}assert.ok(ready,'real service startup');
    proxy.setSecureContext({key:fs.readFileSync(info.key),cert:fs.readFileSync(info.certificate)});
    browser=await chromium.launch({headless:true,executablePath:process.env.POWERCOMMSCADA_TEST_BROWSER||'/usr/bin/google-chrome'});
    const context=await browser.newContext({ignoreHTTPSErrors:true}),page=await context.newPage();
    const errorsOnPage=[],requests=[];page.on('pageerror',e=>errorsOnPage.push(e.message));
    page.on('request',r=>{const url=new URL(r.url());if(url.pathname.startsWith('/api/v1/'))requests.push({path:url.pathname,method:r.method()});});
    await page.goto(`${origin}/login`);
    await page.getByRole('radio',{name:'采集转发'}).check();
    await page.locator('#password').fill(password);
    const loginResponse=page.waitForResponse(r=>new URL(r.url()).pathname==='/api/v1/auth/login'&&r.request().method()==='POST');
    await page.locator('#login-button').click();const login=await loginResponse;assert.equal(login.status(),200);
    await page.getByRole('region',{name:'采集转发快捷设置'}).waitFor({timeout:30000});
    const setup=page.getByRole('region',{name:'采集转发快捷设置'});
    await setup.getByLabel('采集通道装置 IP 地址').fill('192.0.2.10');
    await setup.getByLabel('装置 1 的点表').setInputFiles(workbook);
    const saving=page.waitForResponse(r=>new URL(r.url()).pathname==='/api/v1/engineering/setup'&&r.request().method()==='POST');
    await page.getByRole('button',{name:'生成并浏览'}).click();const saved=await saving;assert.ok([200,201].includes(saved.status()),`save HTTP ${saved.status()}`);
    const browse=page.getByRole('region',{name:'采集点浏览'});await browse.waitFor({timeout:120000});
    await browse.getByText('1252 个点位',{exact:true}).waitFor({timeout:120000});
    assert.equal(await browse.locator('tbody tr').count(),1252,'all recognized points appear in the browsing page');
    assert.ok(await browse.getByRole('cell',{name:'遥信',exact:true}).count()>0,'multi-sheet status points are displayed');
    assert.ok(await browse.getByRole('cell',{name:'遥测',exact:true}).count()>0,'multi-sheet analog points are displayed');
    await browse.getByText(/草稿尚未发布，暂无实时数据/).waitFor();
    assert.equal(await browse.getByRole('columnheader',{name:'候选地址'}).count(),1);
    const receipt=await saved.json();const setupResponse=await context.request.get(`${origin}/api/v1/engineering/setup?${new URLSearchParams({projectId:receipt.projectId,revisionId:receipt.revisionId})}`);
    assert.equal(setupResponse.status(),200);const stored=await setupResponse.json();
    const source=stored.setup.sources[0],file=source.files[0];assert.equal(source.remoteAddress,'192.0.2.10');assert.equal(source.port,2404);assert.equal(source.commonAddress,1);assert.equal(file.ioaStart,1);
    assert.equal(file.sha256,createHash('sha256').update(original).digest('hex'));
    assert.equal(stored.pointCount,1252,'all identified telemetry and status points were generated');
    assert.equal(requests.filter(r=>r.path==='/api/v1/engineering/generate'&&r.method==='POST').length,1,'one click produces exactly one draft generation');
    assert.ok(requests.filter(r=>r.path==='/api/v1/forwarding/sources'&&r.method==='GET').length>1,'browser loads every source page');
    assert.ok(!requests.some(r=>r.path==='/api/v1/forwarding/draft'&&r.method==='PUT'||/publication|publish/.test(r.path)),'preview neither saves forwarding nor publishes');
    console.log(JSON.stringify({saveStatus:saved.status(),fileMatches:true,ioaStart:file.ioaStart,pointCount:stored.pointCount,browsedPoints:await browse.locator('tbody tr').count(),pageErrors:errorsOnPage}));
    assert.deepEqual(errorsOnPage,[]);
  }finally{
    await browser?.close().catch(()=>{});
    if(info)await control('quit').catch(()=>{});
    if(fixture&&fixture.exitCode===null){await new Promise(resolve=>{const timer=setTimeout(()=>{fixture.kill('SIGTERM');resolve();},5000);fixture.once('exit',()=>{clearTimeout(timer);resolve();});});}
    for(const socket of sockets)socket.destroy();await new Promise(resolve=>proxy.close(resolve));
  }
}
main().catch(error=>{console.error(error.message);process.exitCode=1;});
