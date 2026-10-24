// Formal Chrome against the independent native MySQL cumulative-input trial.
const fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict');
const http=require('node:http'),https=require('node:https'),net=require('node:net');
const {setTimeout:delay}=require('node:timers/promises'),{chromium}=require('playwright');
const root=path.resolve(process.argv[2]),read=name=>JSON.parse(fs.readFileSync(path.join(root,name)));
const manifest=read('manifest.json'),access=read('access.json');assert.equal(manifest.scenarioProfile,'counter-input');assert.equal(manifest.readOnly,true);
const upstreamOrigin=new URL(access.url).origin;let origin=upstreamOrigin;assert.equal(new URL(origin).hostname,'127.0.0.1');
const evidence={schemaVersion:1,scope:'counter-input',checks:[],errors:[]};
const directory=path.join(root,'browser-counter');fs.mkdirSync(directory,{recursive:true,mode:0o700});
const save=()=>fs.writeFileSync(path.join(directory,'evidence.json'),JSON.stringify(evidence,null,2)+'\n',{mode:0o600});
const until=async(read,predicate)=>{const deadline=Date.now()+30000;while(Date.now()<deadline){const value=await read();if(predicate(value))return value;await delay(200);}throw Error('Counter browser state did not converge');};
const pass=name=>{evidence.checks.push(name);save();console.log('PASS: '+name);};
async function browserTransport(){
  // Match the existing minimal_loop TLS fixture: the shipped Secure cookie is
  // used over HTTPS, never stripped or rewritten. This test-only local TLS
  // terminator maps its known front origin to the runner's configured origin.
  // Response bodies, cookie attributes and WebSocket frames remain unchanged.
  const upstream=new URL(upstreamOrigin),sockets=new Set();
  const headers=original=>{const value={...original,host:upstream.host};if(value.origin===origin)value.origin=upstreamOrigin;return value;};
  const server=https.createServer({key:fs.readFileSync(path.join(root,'certificates/localhost.key')),cert:fs.readFileSync(path.join(root,'certificates/localhost.crt'))},(request,response)=>{
    const forwarded=http.request({hostname:'127.0.0.1',port:upstream.port,path:request.url,method:request.method,headers:headers(request.headers)},incoming=>{response.writeHead(incoming.statusCode,incoming.headers);incoming.pipe(response);});forwarded.on('error',()=>{if(!response.headersSent)response.writeHead(502);response.end();});request.on('aborted',()=>forwarded.destroy());request.pipe(forwarded);
  });
  server.on('connection',socket=>{sockets.add(socket);socket.on('close',()=>sockets.delete(socket));});
  server.on('upgrade',(request,socket,head)=>{const forwarded=net.connect(Number(upstream.port),'127.0.0.1',()=>{const lines=[`${request.method} ${request.url} HTTP/${request.httpVersion}`,...Object.entries(headers(request.headers)).flatMap(([key,value])=>Array.isArray(value)?value.map(item=>`${key}: ${item}`):[`${key}: ${value}`])];forwarded.write(lines.join('\r\n')+'\r\n\r\n');if(head.length)forwarded.write(head);socket.pipe(forwarded).pipe(socket);});sockets.add(forwarded);forwarded.on('close',()=>sockets.delete(forwarded));for(const stream of [socket,forwarded])stream.on('error',()=>{socket.destroy();forwarded.destroy();});});
  await new Promise((resolve,reject)=>{server.once('error',reject);server.listen(0,'127.0.0.1',resolve);});origin='https://127.0.0.1:'+server.address().port;evidence.transport={kind:'private-tls-termination',frontOrigin:origin,upstreamOrigin,originMapping:'exact front origin only; other origins preserved for rejection',cookieAttributes:'unchanged',payloads:'unchanged'};
  return async()=>{for(const socket of sockets)socket.destroy();await new Promise(resolve=>server.close(resolve));};
}

(async()=>{
  const stop=await browserTransport();let browser;
  try{
    browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
    const context=await browser.newContext({ignoreHTTPSErrors:true,timezoneId:'Asia/Shanghai',viewport:{width:1440,height:1080}}),page=await context.newPage();
    page.on('pageerror',error=>evidence.errors.push(error.message));
    await page.goto(origin+'/login');await page.locator('#username').fill(access.username);await page.locator('#password').fill(access.password);await page.locator('#login-button').click();await page.waitForURL(/\/(ops|workspaces|engineering)(?:[?#]|$)/);await page.goto(origin+'/ops');
    await page.locator('#screen-runtime-root [data-action="scenarios"]').click();await page.locator('[data-ops-view="realtime"]').click();
    // section has aria-label without an explicit region role in some engines.
    const panel=page.locator('section[aria-label="实时数据浏览"]');await panel.getByLabel('选择授权数据工程').selectOption(manifest.projectId);
    await until(()=>panel.textContent(),text=>text.includes('16777217')&&text.includes('2147483647')&&text.includes('2 / 2 点当前有效'));
    pass('Published real-time point table preserves both exact cumulative integers');await page.screenshot({path:path.join(directory,'realtime.png')});
    const points=read('engineering/point-table.json');
    const target=points.find(p=>p.typeId===37);const row=panel.locator('tbody tr').filter({hasText:target.name});await row.getByRole('button',{name:'历史',exact:true}).click();
    const history=page.getByRole('dialog',{name:target.name+'历史',exact:true});await history.getByRole('button',{name:'查询历史',exact:true}).click();await history.locator('tbody tr').first().waitFor();
    await until(()=>history.textContent(),text=>text.includes('-2147483648')&&text.includes('BCR 序号 31')&&text.includes('进位 CY')&&text.includes('调整 CA')&&text.includes('无效 IV'));
    assert.ok(await history.locator('svg[aria-label$="数值历史散点图"] circle').count()>1);assert.ok(await history.locator('.pc-data-exact-number').evaluateAll(values=>values.every(value=>value.getBoundingClientRect().height<=parseFloat(getComputedStyle(value).lineHeight)+1)),'Exact integer digits must stay on one line');pass('Original history renders signed counter limits, BCR flags, both clocks and numeric scatter');await page.screenshot({path:path.join(directory,'history.png')});
    await history.getByRole('button',{name:'关闭历史侧栏'}).click();await page.locator('#ops-tab-screen').click();
    const runtime=page.locator('#screen-runtime-root');await runtime.locator('[data-view="equipment"]').first().click();
    const cards=runtime.locator('[data-mode="cards"]');if(await cards.count())await cards.first().click();
    await page.screenshot({path:path.join(directory,'professional-list.png')});
    const equipment=read('engineering/equipment.json').equipment;
    for(const point of points){
      const device=equipment.find(e=>e.code===point.channelId+':'+point.equipmentCode);assert.ok(device);
      await runtime.locator(`[data-device="${device.equipmentId}"]`).first().click();
      const drawer=runtime.getByRole('dialog');await until(()=>drawer.textContent(),text=>text.includes(String(point.value))&&text.includes(point.label));
      await page.screenshot({path:path.join(directory,'professional-'+point.deviceId+'.png')});
      await drawer.getByRole('button',{name:'关闭设备详情',exact:true}).click();
    }
    pass('Formal professional equipment drawers display configured discharge and operation count roles');
    assert.deepEqual(evidence.errors,[]);save();await context.close();
  }catch(error){evidence.failure=error.stack;save();throw error;}finally{if(browser)await browser.close();await stop();}
})().catch(error=>{console.error(error.message);process.exitCode=1;});
