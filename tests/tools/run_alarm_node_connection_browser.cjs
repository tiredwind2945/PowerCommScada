const {chromium}=require('playwright');const assert=require('node:assert/strict');
(async()=>{const browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});try{
 const page=await browser.newPage({viewport:{width:1400,height:1000}}),errors=[];let status='unknown',reason,writes=0;
 page.on('pageerror',e=>errors.push(e.message));page.on('request',r=>{if(r.method()==='POST')writes++;});
 await page.route('**/api/v1/alarms/states?**',async route=>{const response=await route.fetch(),body=await response.json();body.states[0].state.synchronized=false;body.states[0].state.indeterminate=true;body.states[0].nodeConnection={schemaVersion:1,status,sessionEpoch:status==='unknown'?'0':'7',observedTime:status==='unknown'?null:{seconds:'100',nanos:0}};if(reason)body.states[0].nodeConnection.disconnectReason=reason;await route.fulfill({json:body});});
 await page.goto(process.argv[2]);await page.getByText('节点会话：未知（当前进程暂无连接观测）',{exact:true}).waitFor();
 status='connected';await page.getByRole('button',{name:'刷新状态',exact:true}).click();await page.getByText('节点会话：已连接（数据同步另行核对）',{exact:true}).waitFor();assert.match(await page.locator('#alarm-current-state-rows').innerText(),/陈旧 \/ 待同步/);
 status='disconnected';await page.getByRole('button',{name:'刷新状态',exact:true}).click();await page.getByText('节点会话：已观察到断开（不等同现场通道故障）',{exact:true}).waitFor();
 for(const [value,label] of [['configuration_changed','发布配置刷新'],['center_processing_failed','中心处理失败或容量受限'],['transport_disconnected','传输连接中断，根因待核查']]){reason=value;await page.getByRole('button',{name:'刷新状态',exact:true}).click();await page.getByText(`节点会话：${label}（不等同现场通道故障）`,{exact:true}).waitFor();assert.match(await page.locator('#alarm-current-state-rows').innerText(),/陈旧 \/ 待同步/);}
 await page.screenshot({path:'/tmp/alarm-node-connection.png',fullPage:true});assert.equal(writes,0);assert.deepEqual(errors,[]);console.log('PASS: unknown/connected/disconnected evidence, classified close reasons, independent stale state, no mutation request');
}finally{await browser.close();}})().catch(e=>{console.error(e);process.exit(1);});
