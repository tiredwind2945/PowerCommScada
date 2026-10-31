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
  const received=[],receiverErrors=[],sockets=new Set();
  const proxy=tls.createServer(socket=>{if(!info)return socket.destroy();const upstream=net.connect(info.httpPort,'127.0.0.1');for(const s of [socket,upstream]){sockets.add(s);s.on('error',()=>{socket.destroy();upstream.destroy();});s.on('close',()=>sockets.delete(s));}socket.pipe(upstream).pipe(socket);});
  proxy.on('tlsClientError',()=>{});await new Promise(resolve=>proxy.listen(0,'127.0.0.1',resolve));
  const origin=`https://127.0.0.1:${proxy.address().port}`;
  const control=async(action,fields={})=>{const response=await fetch(`http://127.0.0.1:${info.controlPort}/control`,{method:'POST',headers:{'X-Test-Token':info.controlToken,'Content-Type':'application/json'},body:JSON.stringify({action,...fields}),signal:AbortSignal.timeout(15000)});assert.equal(response.status,200);return response.json();};
  try {
    receiver=spawn('python3',[path.resolve(__dirname,'../tools/patrol_udp_receiver.py'),'--host','127.0.0.1','--port','0'],{stdio:['ignore','pipe','pipe']});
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
    await setup.getByLabel('采集通道装置 IP 地址').fill('127.0.0.1');await setup.getByText('连接高级设置').click();await setup.getByLabel('采集通道端口').fill(String(info.devicePort));
    const pointCount=process.env.POWERCOMMSCADA_PATROL_MANY_POINTS==='1'?1252:2;
    const extraRows=Array.from({length:pointCount-2},(_,i)=>`extra-${String(i).padStart(4,'0')},模拟点${i},single_point,${3000+i},1\n`).join('');
    await setup.getByLabel('装置 1 的点表').setInputFiles({name:'simulated.csv',mimeType:'text/csv',buffer:Buffer.from('sourcePointId,name,type,ioa,typeId\nsim-status,模拟开关,single_point,1001,1\nsim-analog,模拟温度,analog,2001,13\n'+extraRows)});
    const automaticSave=automatic?page.waitForResponse(r=>new URL(r.url()).pathname==='/api/v1/forwarding/draft'&&r.request().method()==='PUT',{timeout:90000}):null;
    await page.getByRole('button',{name:'生成并浏览'}).click();const browse=page.getByRole('region',{name:'采集点浏览'});await browse.waitFor({timeout:60000});await browse.getByText('模拟开关').waitFor();await browse.getByText('模拟温度').waitFor();assert.match(await browse.innerText(),/草稿尚未发布/);assert.deepEqual(received,[]);assert.equal((await control('status')).clients,0);
    let statusMonitor=41,analogMonitor=42,station=7,saved;
    const patrol=page.getByRole('region',{name:'巡视主机转发配置'});assert.equal(await patrol.isVisible(),false);
    if(automatic){saved=await automaticSave;station=0;}
    else {
      await page.getByText('巡视主机转发设置').click();await patrol.getByText('报文说明与更多操作').click();assert.match(await patrol.innerText(),/不包含完整质量/);assert.match(await patrol.innerText(),/缺少源时标时使用发送时刻/);await patrol.getByLabel('巡视主机 IP').fill('127.0.0.1');await patrol.getByLabel('UDP 接收端口').fill(String(receiverPort));await patrol.getByLabel('巡视站号').fill('7');
      await delay(300);assert.deepEqual(received,[],'input only must not transmit');assert.equal((await control('status')).clients,0);
      await patrol.getByRole('button',{name:'读取采集点并配置索引'}).click();
      if(pointCount>2){await patrol.getByText('批量填充连续索引').click();await patrol.getByLabel('连续索引起点（可选）').fill('0');await patrol.getByRole('button',{name:'按下方顺序填充索引'}).click();statusMonitor=Number(await patrol.getByLabel('模拟开关巡视监控索引').inputValue());analogMonitor=Number(await patrol.getByLabel('模拟温度巡视监控索引').inputValue());assert.notEqual(statusMonitor,analogMonitor);}
      else {await patrol.getByLabel('模拟开关巡视监控索引').fill('41');await patrol.getByLabel('模拟温度巡视监控索引').fill('42');}
      await patrol.getByLabel(/我已核对站号/).check();
      const saving=page.waitForResponse(r=>new URL(r.url()).pathname==='/api/v1/forwarding/draft'&&r.request().method()==='PUT');await patrol.getByRole('button',{name:'保存巡视转发草稿'}).click();saved=await saving;
    }
    if(saved.status()!==200){const details={status:saved.status(),body:await saved.text(),fixture:await control('status'),logs:{}};for(const key of ['scadaLog','forwardLog'])if(info[key]&&fs.existsSync(info[key]))details.logs[key]=fs.readFileSync(info[key],'utf8').split('\n').slice(-150).join('\n');console.error('Forwarding save diagnostics:',JSON.stringify(details));if(process.env.POWERCOMMSCADA_PATROL_FAILURE_EVIDENCE)fs.writeFileSync(process.env.POWERCOMMSCADA_PATROL_FAILURE_EVIDENCE,JSON.stringify(details,null,2)+'\n',{flag:'wx',mode:0o600});throw Error(`forwarding draft save failed: ${saved.status()}`);}
    if(automatic){
      const sent=saved.request().postDataJSON(),config=sent.configuration;assert.equal(config.destinations.length,1);assert.equal(config.destinations[0].udpSender.remoteAddress,'127.0.0.1');assert.equal(config.destinations[0].udpSender.remotePort,receiverPort);assert.equal(config.mappings.length,pointCount);
      let cursor='',points=[];do{const params=new URLSearchParams({projectId:'default-project',revisionId:sent.revisionId,limit:'128',...(cursor?{afterPointId:cursor}:{})});const response=await context.request.get(`${origin}/api/v1/forwarding/sources?${params}`);assert.equal(response.status(),200);const body=await response.json();points.push(...body.points);cursor=body.nextAfterPointId;}while(cursor);
      const indexOf=name=>config.mappings.find(mapping=>mapping.sourcePointId===points.find(point=>point.name===name)?.pointId)?.udpAddress.monitorIndex;
      statusMonitor=indexOf('模拟开关');analogMonitor=indexOf('模拟温度');assert.ok(Number.isInteger(statusMonitor)&&Number.isInteger(analogMonitor)&&statusMonitor!==analogMonitor);
      await page.getByText(`已生成采集草稿及 ${pointCount} 个模拟转发映射`,{exact:false}).waitFor();
    }else await patrol.getByText(`已保存 ${pointCount} 个巡视点映射到草稿`,{exact:false}).waitFor();
    console.log(`PASS: ${pointCount} patrol points saved, zero UDP before publication`);await delay(300);assert.deepEqual(received,[],'saving draft must not transmit');assert.equal((await control('status')).clients,0);
    let unexpectedDialog='';page.on('dialog',async dialog=>{unexpectedDialog=dialog.message();await dialog.dismiss();});await (automatic?page.locator('.ps-preview-bar').getByRole('button',{name:'检查并发布'}):patrol.getByRole('button',{name:'检查并发布'})).click();
    await until(async()=>await page.locator('#publication-flow-confirm').isVisible()&&await page.locator('#publication-flow-confirm').isEnabled(),'publication review',60000);
    assert.equal(unexpectedDialog,'','publication preparation should not ask for a duplicate confirmation');
    assert.match(await page.locator('#publication-flow-summary').innerText(),/点表缺失时生成的是候选值/);
    assert.deepEqual(received,[],'publication review must not transmit');console.log('PASS: publication review prepared, zero UDP');
    const offlineFirst=process.env.POWERCOMMSCADA_PATROL_OFFLINE_FIRST==='1';
    if(offlineFirst) {await control('device-stop'); console.log('PASS: local IEC104 simulator stopped before publication');}
    await page.locator('#publication-flow-confirm').click();
    try {await until(async()=>(await page.locator('#publication-flow-status').textContent()).includes('发布完成'),'publication confirmed',60000);}
    catch(error) {
      const details={ui:await page.locator('#publication-flow-panel').innerText(),fixture:await control('status'),logs:{}};
      const publicationId=await page.locator('#publication-task-id').inputValue();
      if(publicationId){const response=await context.request.get(`${origin}/api/v1/publication-tasks?${new URLSearchParams({projectId:'default-project',publicationId})}`);details.task={status:response.status(),body:await response.json()};}
      for (const key of ['scadaLog','forwardLog']) if(info[key]&&fs.existsSync(info[key])) details.logs[key]=fs.readFileSync(info[key],'utf8').split('\n').slice(-50).join('\n');
      console.error('Publication diagnostics:',JSON.stringify(details));
      if(process.env.POWERCOMMSCADA_PATROL_FAILURE_EVIDENCE)fs.writeFileSync(process.env.POWERCOMMSCADA_PATROL_FAILURE_EVIDENCE,JSON.stringify(details,null,2)+'\n',{flag:'wx',mode:0o600});
      throw error;
    }
    if(offlineFirst) {assert.deepEqual(received,[],'offline device cannot send data');await control('device-start');console.log('PASS: offline configuration published; local IEC104 simulator restarted');}
    await until(async()=>(await control('status')).clients===1,'104 simulator connected');
    await control('update',{value:true});await until(()=>received.some(x=>x.status==='received'&&x.station===station&&x.monitor===statusMonitor&&x.type==='status'&&x.value==='合'),'patrol UDP point value',30000);
    await control('update',{ioa:2001,value:12.25});await until(()=>received.some(x=>x.status==='received'&&x.station===station&&x.monitor===analogMonitor&&x.type==='analog'&&x.value==='12.250000'),'patrol UDP analog value',30000);
    assert.equal(received.filter(x=>x.status==='rejected').length,0);assert.deepEqual(errors,[]);assert.equal(requests.filter(x=>x.method==='PUT'&&x.path==='/api/v1/forwarding/draft').length,1,'only one forwarding save');assert.equal(requests.filter(x=>x.method==='POST'&&x.path==='/api/v1/publication-tasks/dispatch').length,1,'only one dispatch');succeeded=true;
    console.log('PASS: real center quick page → draft only/no UDP → explicit publication → simulated IEC104 value → separate local patrol UDP receiver');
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
