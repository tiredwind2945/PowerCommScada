"use strict";
// Isolated real SCADA + Forward + IEC 104 simulator and local UDP receiver.
// Never uses a field device or a real patrol host.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const net=require('node:net');
const tls=require('node:tls');
const readline=require('node:readline');
const {spawn}=require('node:child_process');
const {randomBytes}=require('node:crypto');
const {chromium}=require('playwright');
const delay=ms=>new Promise(resolve=>setTimeout(resolve,ms));
async function waitExit(process,timeout=8000){if(!process||process.exitCode!==null||process.signalCode!==null)return true;return await new Promise(resolve=>{const timer=setTimeout(()=>resolve(false),timeout);process.once('exit',()=>{clearTimeout(timer);resolve(true);});});}
async function until(fn,description,ms=30000){const end=Date.now()+ms;let last;while(Date.now()<end){last=await fn();if(last)return last;await delay(150);}throw Error(`timeout: ${description}; last=${JSON.stringify(last)}`);}
async function main(){
  assert.ok(process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE?.startsWith('powercommscada_loop_'));
  assert.equal(process.env.POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION,'1');
  const password=randomBytes(24).toString('base64url');let info,fixture,browser,receiver,receiverPort,fixtureErrors='',succeeded=false;
  const automatic=process.env.POWERCOMMSCADA_PATROL_AUTO==='1';
  const repeat=process.env.POWERCOMMSCADA_PATROL_EDIT==='1';
  const received=[],receiverErrors=[],sockets=new Set();
  const proxy=tls.createServer(socket=>{if(!info)return socket.destroy();const upstream=net.connect(info.httpPort,'127.0.0.1');for(const s of [socket,upstream]){sockets.add(s);s.on('error',()=>{socket.destroy();upstream.destroy();});s.on('close',()=>sockets.delete(s));}socket.pipe(upstream).pipe(socket);});
  proxy.on('tlsClientError',()=>{});await new Promise(resolve=>proxy.listen(0,'127.0.0.1',resolve));
  const origin=`https://127.0.0.1:${proxy.address().port}`;
  const control=async(action,fields={})=>{const response=await fetch(`http://127.0.0.1:${info.controlPort}/control`,{method:'POST',headers:{'X-Test-Token':info.controlToken,'Content-Type':'application/json'},body:JSON.stringify({action,...fields}),signal:AbortSignal.timeout(15000)});assert.equal(response.status,200);return response.json();};
  try {
    receiver=spawn('python3',[path.resolve(__dirname,'../acceptance/patrol_udp_receiver.py'),'--host','127.0.0.1','--port','0'],{stdio:['ignore','pipe','pipe']});
    receiver.stderr.on('data',x=>receiverErrors.push(String(x)));
    const lines=readline.createInterface({input:receiver.stdout});
    receiverPort=await new Promise((resolve,reject)=>{const timer=setTimeout(()=>reject(Error('receiver startup timeout')),10000);receiver.once('exit',code=>reject(Error(`receiver exited ${code}`)));lines.on('line',line=>{const item=JSON.parse(line);if(item.status==='listening'){clearTimeout(timer);resolve(item.port);}else received.push(item);});});
    fixture=spawn(process.argv[2],[],{env:{...process.env,POWERCOMMSCADA_LOOP_ORIGIN:origin,POWERCOMMSCADA_LOOP_BOOTSTRAP_PASSWORD:password,POWERCOMMSCADA_LOOP_DATA_BROWSER:'1',...(automatic?{POWERCOMMSCADA_LOOP_PATROL_SIMULATION:'1',POWERCOMMSCADA_LOOP_PATROL_SIMULATION_PORT:String(receiverPort)}:{})},stdio:['ignore','pipe','pipe']});
    fixture.stderr.on('data',data=>{fixtureErrors=(fixtureErrors+data).slice(-12000);});
    info=await new Promise((resolve,reject)=>{let out='';const timer=setTimeout(()=>reject(Error('fixture startup timeout')),180000);fixture.once('exit',code=>{clearTimeout(timer);reject(Error(`fixture exited ${code}: ${fixtureErrors}`));});fixture.stdout.on('data',data=>{out+=data;const end=out.indexOf('\n');if(end>=0){clearTimeout(timer);try{resolve(JSON.parse(out.slice(0,end)));}catch(e){reject(e);}}});});
    await until(async()=>{try{return (await fetch(`http://127.0.0.1:${info.httpPort}/api/v1/health`)).status===200;}catch{return false;}},'service startup');
    await control('forward-start');await until(async()=>(await control('status')).forwardRunning,'Forward process startup');
    proxy.setSecureContext({key:fs.readFileSync(info.key),cert:fs.readFileSync(info.certificate)});
    browser=await chromium.launch({headless:true,executablePath:process.env.POWERCOMMSCADA_TEST_BROWSER||'/usr/bin/google-chrome'});
    const context=await browser.newContext({ignoreHTTPSErrors:true}),page=await context.newPage();const errors=[],requests=[];page.on('pageerror',e=>errors.push(e.message));page.on('request',request=>requests.push({method:request.method(),path:new URL(request.url()).pathname}));
    await page.goto(`${origin}/login`);await page.getByRole('radio',{name:'采集转发'}).waitFor();for(const business of ['采集转发','辅控系统','集控系统'])assert.equal(await page.getByRole('radio',{name:business}).count(),1);await page.getByRole('radio',{name:'采集转发'}).check();await page.locator('#password').fill(password);
    const loginResponse=page.waitForResponse(r=>new URL(r.url()).pathname==='/api/v1/auth/login'&&r.request().method()==='POST');await page.locator('#login-button').click();assert.equal((await loginResponse).status(),200);
    const setup=page.getByRole('region',{name:'采集转发快捷设置'});await setup.waitFor({timeout:30000});
    for(const section of ['overview','acquisition','forwarding','publication']) assert.equal(await page.locator(`#engineering-nav-${section}`).isDisabled(),true,`${section} must remain disabled before initial generation`);
    assert.equal(await page.locator('#engineering-nav-setup').isDisabled(),false);
    assert.equal(await page.getByRole('link',{name:'运行监控'}).count(),0);
    assert.equal(await page.locator('.pc-app-navigation [aria-disabled="true"]').count()>=2,true);
    assert.equal(await page.locator('#engineering-other-settings summary').getAttribute('aria-disabled'),'true');
    await setup.getByLabel('采集通道装置 IP 地址').fill('127.0.0.1');await setup.getByText('连接高级设置').click();await setup.getByLabel('采集通道端口').fill(String(info.devicePort));
    if(!automatic){
      await setup.getByLabel('接收端 IP 地址').fill('127.0.0.1');
      await setup.getByText('接收端高级设置').click();
      await setup.getByLabel('UDP 接收端口').fill(String(receiverPort));
      await setup.getByLabel('报文站号').fill('7');
    }
    const pointCount=process.env.POWERCOMMSCADA_PATROL_MANY_POINTS==='1'?1252:2;
    const extraRows=Array.from({length:pointCount-2},(_,i)=>`extra-${String(i).padStart(4,'0')},模拟点${i},single_point,${3000+i},1\n`).join('');
    const goodFile={name:'simulated.csv',mimeType:'text/csv',buffer:Buffer.from('sourcePointId,name,type,ioa,typeId\nsim-status,模拟开关,single_point,1001,1\nsim-analog,模拟温度,analog,2001,13\n'+extraRows)};
    if(repeat)goodFile.buffer=Buffer.from('sourcePointId,name,type,ioa,typeId,monitorIndex\nsim-status,模拟开关,single_point,1001,1,0\nsim-analog,模拟温度,analog,2001,13,77\n');
    if(!automatic){
      await setup.getByLabel('装置 1 的点表').setInputFiles({name:'unsupported.csv',mimeType:'text/csv',buffer:Buffer.from('sourcePointId,name,type,ioa,typeId\ndouble-status,双点状态,double_point,1001,3\n')});
      await page.getByRole('button',{name:'发布并运行'}).click();
      await page.getByText(/不支持快捷转发/).first().waitFor({timeout:60000});
      assert.equal(requests.filter(x=>x.path==='/api/v1/engineering/generate').length,0,'unsupported type must not generate a draft');
      assert.equal(await page.locator('#engineering-nav-acquisition').isDisabled(),true,'saving incomplete setup does not unlock navigation');
      await page.reload();
      const businessChoice=page.locator('.pc-business-card').filter({hasText:'采集转发'});
      await until(async()=>await setup.count() || await businessChoice.count(),'restored setup or business selector',30000);
      if(await businessChoice.count()) await businessChoice.click();
      try { await setup.getByLabel('替换 unsupported.csv').waitFor({state:'attached',timeout:30000}); }
      catch(error) { console.error('Reload diagnostics:', page.url(), (await page.locator('body').innerText()).slice(0,3000)); throw error; }
      assert.equal(await page.locator('#engineering-nav-acquisition').isDisabled(),true,'reloading an incomplete saved setup must keep navigation locked');
      await setup.getByLabel('接收端 IP 地址').fill('127.0.0.1');
      await setup.getByText('接收端高级设置').click();
      await setup.getByLabel('UDP 接收端口').fill(String(receiverPort));
      await setup.getByLabel('报文站号').fill('7');
      await setup.getByLabel('替换 unsupported.csv').setInputFiles(goodFile);
      console.log('PASS: unsupported double point is rejected before generating the collection draft');
    }else await setup.getByLabel('装置 1 的点表').setInputFiles(goodFile);
    if(process.env.POWERCOMMSCADA_UNIFIED_SCREENSHOT){const target=path.resolve(process.env.POWERCOMMSCADA_UNIFIED_SCREENSHOT);fs.mkdirSync(path.dirname(target),{recursive:true});await page.screenshot({path:target,fullPage:true});}
    const saving=page.waitForResponse(r=>new URL(r.url()).pathname==='/api/v1/forwarding/draft'&&r.request().method()==='PUT',{timeout:90000});
    const offlineFirst=process.env.POWERCOMMSCADA_PATROL_OFFLINE_FIRST==='1';
    if(offlineFirst) await control('device-stop');
    await page.getByRole('button',{name:automatic?'生成并浏览':'发布并运行'}).click();
    let statusMonitor=repeat?0:1,analogMonitor=repeat?77:2,station=automatic?0:7;
    const saved=await saving;
    if(saved.status()!==200){const details={status:saved.status(),body:await saved.text(),fixture:await control('status'),logs:{}};for(const key of ['scadaLog','forwardLog'])if(info[key]&&fs.existsSync(info[key]))details.logs[key]=fs.readFileSync(info[key],'utf8').split('\n').slice(-150).join('\n');console.error('Forwarding save diagnostics:',JSON.stringify(details));if(process.env.POWERCOMMSCADA_PATROL_FAILURE_EVIDENCE)fs.writeFileSync(process.env.POWERCOMMSCADA_PATROL_FAILURE_EVIDENCE,JSON.stringify(details,null,2)+'\n',{flag:'wx',mode:0o600});throw Error(`forwarding draft save failed: ${saved.status()}`);}
    const savedRequest=saved.request().postDataJSON(),savedDestination=savedRequest.configuration.destinations[0];
    assert.equal(savedDestination.udpSender.remoteAddress,'127.0.0.1');assert.equal(savedDestination.udpSender.remotePort,receiverPort);
    assert.equal(savedDestination.udpSender.stationId,station,'saved station must match the reviewed value');
    const sent=saved.request().postDataJSON(),config=sent.configuration;
    assert.equal(config.destinations.length,1);assert.equal(config.destinations[0].udpSender.remoteAddress,'127.0.0.1');assert.equal(config.destinations[0].udpSender.remotePort,receiverPort);assert.equal(config.mappings.length,pointCount);
    let cursor='',points=[];do{const params=new URLSearchParams({projectId:'default-project',revisionId:sent.revisionId,limit:'128',...(cursor?{afterPointId:cursor}:{})});const response=await context.request.get(`${origin}/api/v1/forwarding/sources?${params}`);assert.equal(response.status(),200);const body=await response.json();points.push(...body.points);cursor=body.nextAfterPointId;}while(cursor);
    const indexOf=name=>config.mappings.find(mapping=>mapping.sourcePointId===points.find(point=>point.name===name)?.pointId)?.udpAddress.monitorIndex;
    if(automatic){
      station=0;statusMonitor=indexOf('模拟开关');analogMonitor=indexOf('模拟温度');
      await page.getByText(`已生成采集草稿及 ${pointCount} 个模拟转发映射`,{exact:false}).waitFor();
      await page.locator('.ps-preview-bar').getByRole('button',{name:'检查并发布'}).click();
      await until(async()=>await page.locator('#publication-flow-confirm').isVisible()&&await page.locator('#publication-flow-confirm').isEnabled(),'publication review',60000);
      await page.locator('#publication-flow-confirm').click();
    }else {
      assert.equal(indexOf('模拟开关'),statusMonitor);assert.equal(indexOf('模拟温度'),analogMonitor);
    }
    try {await until(async()=>(await page.locator('#publication-flow-status').textContent()).includes('发布完成'),'publication confirmed',60000);}
    catch(error) {
      const details={ui:await page.locator('#engineering-panel').innerText(),fixture:await control('status'),logs:{}};
      for(const key of ['scadaLog','forwardLog']) if(info[key]&&fs.existsSync(info[key])) details.logs[key]=fs.readFileSync(info[key],'utf8').split('\n').slice(-50).join('\n');
      console.error('Publication diagnostics:',JSON.stringify(details));throw error;
    }
    const publicationId=await page.locator('#publication-task-id').inputValue();assert.ok(publicationId);
    const taskResponse=await context.request.get(`${origin}/api/v1/publication-tasks?${new URLSearchParams({projectId:'default-project',publicationId})}`);
    assert.equal(taskResponse.status(),200);const task=await taskResponse.json();
    assert.equal(task.status,'completed');assert.equal(task.revisionId,savedRequest.revisionId);
    const publishedResponse=await context.request.get(`${origin}/api/v1/forwarding/published?${new URLSearchParams({projectId:'default-project'})}`);
    assert.equal(publishedResponse.status(),200);const published=await publishedResponse.json();
    assert.equal(published.revisionId,savedRequest.revisionId,'published forwarding revision must be the reviewed draft');
    assert.equal(published.configuration.destinations[0].udpSender.stationId,station);
    console.log('PASS: completed publication and published forwarding configuration match the saved draft revision');
    const runtimeButton=page.locator('#publication-flow-runtime');
    await until(async()=>await runtimeButton.isVisible(),'runtime entry for the published project',30000);
    assert.equal(await runtimeButton.innerText(),'查看实时数据');
    assert.equal(await page.locator('#publication-flow-cancel').innerText(),'返回工程概况');
    await page.locator('#publication-flow-cancel').click();
    await page.getByRole('heading',{name:'查看当前配置'}).waitFor();
    await page.getByRole('button',{name:'开始编辑'}).waitFor();
    await page.getByRole('button',{name:'查看实时数据'}).waitFor();
    await page.getByRole('button',{name:'发布状态核查'}).click();
    await runtimeButton.waitFor({state:'visible'});
    await runtimeButton.click();
    await page.waitForURL('**/ops');
    await page.getByRole('tab',{name:'实时数据',selected:true}).waitFor();
    await page.getByRole('heading',{name:'实时点表'}).waitFor();
    assert.equal(await page.getByRole('link',{name:'工程配置'}).count(),1,'workspace navigation unlocks after generation and publication');
    await page.getByRole('button',{name:'模拟开关',exact:true}).waitFor();
    const kindFilter=page.getByLabel('筛选点位类型');
    await kindFilter.selectOption('signal');
    await page.getByRole('button',{name:'模拟开关',exact:true}).waitFor();
    await until(async()=>await page.getByRole('button',{name:'模拟温度',exact:true}).count()===0,'signal filter');
    await kindFilter.selectOption('measurement');
    await page.getByRole('button',{name:'模拟温度',exact:true}).waitFor();
    await until(async()=>await page.getByRole('button',{name:'模拟开关',exact:true}).count()===0,'measurement filter');
    await kindFilter.selectOption('');
    await page.getByRole('button',{name:'模拟开关',exact:true}).waitFor();
    await page.getByRole('button',{name:'模拟温度',exact:true}).waitFor();
    console.log('PASS: real-time directory filters signals and measurements before pagination');
    assert.equal(await page.getByText('进入辅控运行画面').count(),0);
    assert.equal(await page.getByLabel('选择授权数据工程').inputValue(),'default-project');
    console.log('PASS: forward publication opens the published project in real-time data');
    if(offlineFirst) await control('device-start');
    await until(async()=>(await control('status')).clients===1,'104 simulator connected');
    await control('update',{value:true});await until(()=>received.some(x=>x.status==='received'&&x.station===station&&x.monitor===statusMonitor&&x.type==='status'&&x.value==='合'),'patrol UDP point value',30000);
    await control('update',{ioa:2001,value:12.25});await until(()=>received.some(x=>x.status==='received'&&x.station===station&&x.monitor===analogMonitor&&x.type==='analog'&&x.value==='12.250000'),'patrol UDP analog value',30000);
    assert.equal(received.filter(x=>x.status==='rejected').length,0);assert.deepEqual(errors,[]);assert.equal(requests.filter(x=>x.method==='PUT'&&x.path==='/api/v1/forwarding/draft').length,1,'only one forwarding save');assert.equal(requests.filter(x=>x.method==='POST'&&x.path==='/api/v1/publication-tasks/dispatch').length,1,'only one dispatch');succeeded=true;
    if(repeat){
      await page.getByRole('link',{name:'工程配置',exact:true}).click();
      await page.locator('#publication-flow-cancel').click();
      await page.getByRole('button',{name:'开始编辑',exact:true}).click();
      await page.getByRole('button',{name:'返回资料配置',exact:true}).click();
      assert.equal(await setup.getByLabel('接收端 IP 地址').inputValue(),'127.0.0.1');
      await setup.getByText('接收端高级设置').click();
      assert.equal(await setup.getByLabel('报文站号').inputValue(),'7');
      await setup.getByLabel('报文站号').fill('8');
      await setup.getByLabel('替换 simulated.csv').setInputFiles({name:'reordered.csv',mimeType:'text/csv',buffer:Buffer.from('sourcePointId,name,type,ioa,typeId\nsim-analog,模拟温度,analog,2001,13\nsim-status,模拟开关,single_point,1001,1\n')});
      const nextSave=page.waitForResponse(r=>new URL(r.url()).pathname==='/api/v1/forwarding/draft'&&r.request().method()==='PUT',{timeout:90000});
      await page.getByRole('button',{name:'发布并运行',exact:true}).click();
      const next=await nextSave;assert.equal(next.status(),200,await next.text());
      const updated=next.request().postDataJSON();
      assert.notEqual(updated.revisionId,savedRequest.revisionId);
      assert.deepEqual(updated.configuration.mappings,config.mappings,'reordered table must preserve point, mapping and monitor identities');
      assert.equal(updated.configuration.destinations[0].destinationId,config.destinations[0].destinationId);
      await until(async()=>await page.locator('#publication-task-id').inputValue()!==publicationId&&(await page.locator('#publication-flow-status').innerText()).includes('发布完成'),'second publication',60000);
      const active=await (await context.request.get(`${origin}/api/v1/forwarding/published?projectId=default-project`)).json();
      assert.equal(active.revisionId,updated.revisionId);assert.equal(active.configuration.destinations[0].udpSender.stationId,8);
      await until(async()=>(await control('status')).clients===1,'reconfigured simulator');
      await control('update',{value:false});await until(()=>received.some(x=>x.station===8&&x.monitor===0&&x.value==='分'),'updated status route');
      await control('update',{ioa:2001,value:17.5});await until(()=>received.some(x=>x.station===8&&x.monitor===77&&x.value==='17.500000'),'updated analog route');
      assert.equal(requests.filter(x=>x.method==='PUT'&&x.path==='/api/v1/forwarding/draft').length,2);
      assert.equal(requests.filter(x=>x.method==='POST'&&x.path==='/api/v1/publication-tasks/dispatch').length,2);
      assert.deepEqual(errors,[]);
      console.log('PASS: same entry edits inherited project, reads receiver settings, preserves indexes 0/77 across row reorder, republishes and receives new UDP values');
    }
    console.log('PASS: real center quick page → generated configuration → publication → simulated IEC104 value → separate local UDP receiver');
    console.log(JSON.stringify({station,monitors:[statusMonitor,analogMonitor],points:pointCount,datagrams:received.length,receiverPort,source:'local IEC104 simulator',samples:received.filter(x=>x.status==='received')}));
  } finally {
    await browser?.close().catch(()=>{});if(info)await control('quit').catch(()=>{});
    let fixtureStopped=await waitExit(fixture);if(!fixtureStopped){fixture.kill('SIGTERM');fixtureStopped=await waitExit(fixture);}
    if(receiver&&receiver.exitCode===null&&receiver.signalCode===null)receiver.kill('SIGTERM');const receiverStopped=await waitExit(receiver);
    for(const socket of sockets)socket.destroy();await new Promise(resolve=>proxy.close(resolve));
    if(succeeded){assert.ok(fixtureStopped&&receiverStopped,'fixture and UDP receiver stopped');console.log('PASS: browser, fixture and UDP receiver closed');}
  }
}
main().catch(error=>{console.error(error.stack||error.message);process.exitCode=1;});
