const {chromium}=require('playwright'),assert=require('node:assert/strict'),fs=require('node:fs');
(async()=>{
 const {record}=await import('../../web/tests/fixtures/alarm-cross-point.mjs');
 const source=JSON.parse(fs.readFileSync('tests/fixtures/channel-state.json','utf8'));
 let observation=structuredClone(source.public),requests=0,denied=false,delay=0;observation.evidence.channel.state='stopped';
 const browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
 try{
  const page=await browser.newPage({viewport:{width:1500,height:1100}}),errors=[];page.on('pageerror',e=>errors.push(e.message));
  await page.route('**/api/v1/alarms/states?**',async route=>{
   requests++;if(denied)return route.fulfill({status:403,json:{error:{code:'FORBIDDEN',message:'权限已撤销'}}});
   if(delay)await new Promise(resolve=>setTimeout(resolve,delay));
   return route.fulfill({json:{schemaVersion:1,projectId:'p',configRevision:'r',states:[{...structuredClone(record),channelState:structuredClone(observation),nodeConnection:{schemaVersion:1,status:'connected',sessionEpoch:'7',observedTime:{seconds:'102',nanos:0}}}]}});
  });
  await page.goto(process.argv[2]);const rows=page.locator('#alarm-current-state-rows');
  await rows.getByText('采集通道：已停止（不等同通信故障）',{exact:true}).waitFor();
  await rows.getByText('查看锚点通道观测',{exact:true}).click();assert.match(await rows.innerText(),/9007199254740993/);assert.match(await rows.innerText(),/123456789/);
  observation.evidence.channel.state='disconnected';
  await page.getByRole('button',{name:'刷新状态',exact:true}).click();await rows.getByText('采集通道：通信连接已断开',{exact:true}).waitFor();
  assert.match(await rows.innerText(),/节点会话：已连接/);assert.match(await rows.innerText(),/活动/);
  await rows.screenshot({path:'/tmp/channel-state-current.png'});
  observation={...structuredClone(source.public),status:'stale',reason:'session_unavailable',validForMillis:0};
  await page.getByRole('button',{name:'刷新状态',exact:true}).click();await rows.getByText('采集通道：状态未知（节点会话不可用）',{exact:true}).waitFor();
  observation=structuredClone(source.public);observation.evidence.channel.state='running';observation.validForMillis=1000;
  await page.getByRole('button',{name:'刷新状态',exact:true}).click();await rows.getByText('采集通道：协议运行就绪（点值质量另查）',{exact:true}).waitFor();
  const before=requests;await rows.getByText('采集通道：状态未知（观测已过期）',{exact:true}).waitFor({timeout:3000});assert.equal(requests,before);
  await rows.screenshot({path:'/tmp/channel-state-expired.png'});
  // A response that is already older than its budget never becomes current.
  observation.validForMillis=100;delay=200;
  await Promise.all([page.waitForResponse(r=>r.url().includes('/api/v1/alarms/states?')),page.getByRole('button',{name:'刷新状态',exact:true}).click()]);
  await page.waitForFunction(()=>!Array.from(document.querySelectorAll('button')).find(b=>b.textContent==='刷新状态')?.disabled);
  assert.equal(await rows.getByText('采集通道：协议运行就绪（点值质量另查）',{exact:true}).count(),0);
  denied=true;await page.getByRole('button',{name:'刷新状态',exact:true}).click();await rows.waitFor({state:'hidden'});assert.equal(await rows.getByText('查看锚点通道观测',{exact:true}).count(),0);assert.deepEqual(errors,[]);
  console.log('PASS: production alarm runtime shows channel stop/disconnect separately from node session, original evidence, local monotonic expiry, delayed-response expiry and revocation; controlled API only');
 }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exit(1);});
