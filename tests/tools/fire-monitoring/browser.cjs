#!/usr/bin/env node
'use strict';
// Formal shipped fire page and independent current-user revocation. The local
// TLS bridge preserves Secure cookies and business payloads byte for byte.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const http=require('node:http'),https=require('node:https'),net=require('node:net');
const {randomBytes}=require('node:crypto'),{setTimeout:delay}=require('node:timers/promises');
const {chromium}=require(require.resolve('playwright',{paths:[path.resolve(__dirname,'../../e2e')]}));
const {mutateIdentityOnce,waitScopeReady,openOperations,changePasswordOnce}=require('./authorization.cjs');
const root=path.resolve(process.argv[2]),read=name=>JSON.parse(fs.readFileSync(path.join(root,name)));
const manifest=read('manifest.json'),access=read('access.json'),projectId=manifest.projectId;
assert.equal(manifest.scenarioProfile,'fire-monitoring');assert.equal(manifest.readOnly,true);
const upstream=new URL(access.url);assert.equal(upstream.hostname,'127.0.0.1');
const artifacts=path.join(root,'browser-evidence');fs.mkdirSync(artifacts,{recursive:true,mode:0o700});
const evidence={schemaVersion:1,scenarioProfile:'fire-monitoring',purpose:'simulation',checks:[],startedAt:new Date().toISOString()};
const save=()=>fs.writeFileSync(path.join(artifacts,'evidence.json'),JSON.stringify(evidence,null,2)+'\n',{mode:0o600});
let origin,browser,server;const sockets=new Set();
async function until(readValue,predicate,label,timeout=30000){const end=Date.now()+timeout;while(Date.now()<end){const value=await readValue();if(predicate(value))return value;await delay(150);}throw Error(label+' timed out');}
async function api(context,route,body){const options={};if(body){const me=await(await context.request.get(origin+'/api/v1/auth/me')).json();options.headers={Origin:origin,'X-CSRF-Token':me.csrfToken};options.data=body;}
  const response=await context.request[body?'post':'get'](origin+route,options),result=await response.json();assert.equal(response.status(),200,JSON.stringify(result));return result;}
async function login(page,username,password){await page.goto(origin+'/login');await page.locator('#username').fill(username);await page.locator('#password').fill(password);await page.locator('#login-button').click();}
async function openFire(page){await openOperations({page,origin});const tab=page.locator('#ops-tab-screen');await tab.click();
  const panel=page.locator('#screen-runtime-root');await panel.locator('[data-view="fire"]').first().waitFor();await panel.locator('[data-view="fire"]').first().click();return panel;}
async function openDevice(panel,device){const cards=panel.locator('[data-mode="cards"]');if(await cards.count())await cards.first().click();
  // The formal list sorts by code and displays eight devices per page. The
  // published directory's first fire role may therefore be on a later page.
  await panel.locator('[data-input="device-search"]').fill(device.code);
  await panel.locator(`[data-device="${device.equipmentId}"]`).first().click();const drawer=panel.getByRole('dialog');await drawer.waitFor();await until(()=>drawer.locator('.aux-monitoring-detail').textContent(),text=>text.includes('当前有效'),'real current fire role');return drawer;}
(async()=>{try{
  const headers=original=>{const value={...original,host:upstream.host};if(value.origin===origin)value.origin=upstream.origin;return value;};
  server=https.createServer({key:fs.readFileSync(path.join(root,'certificates/localhost.key')),cert:fs.readFileSync(path.join(root,'certificates/localhost.crt'))},(request,response)=>{
    const forwarded=http.request({hostname:'127.0.0.1',port:upstream.port,path:request.url,method:request.method,headers:headers(request.headers)},incoming=>{response.writeHead(incoming.statusCode,incoming.headers);incoming.pipe(response);});forwarded.on('error',()=>{if(!response.headersSent)response.writeHead(502);response.end();});request.on('aborted',()=>forwarded.destroy());request.pipe(forwarded);});
  server.on('connection',socket=>{sockets.add(socket);socket.on('close',()=>sockets.delete(socket));});
  server.on('upgrade',(request,socket,head)=>{const forwarded=net.connect(Number(upstream.port),'127.0.0.1',()=>{forwarded.write([`${request.method} ${request.url} HTTP/${request.httpVersion}`,...Object.entries(headers(request.headers)).flatMap(([key,value])=>Array.isArray(value)?value.map(item=>`${key}: ${item}`):[`${key}: ${value}`])].join('\r\n')+'\r\n\r\n');if(head.length)forwarded.write(head);socket.pipe(forwarded).pipe(socket);});sockets.add(forwarded);forwarded.on('close',()=>sockets.delete(forwarded));for(const stream of [socket,forwarded])stream.on('error',()=>{socket.destroy();forwarded.destroy();});});
  await new Promise((resolve,reject)=>{server.once('error',reject);server.listen(0,'127.0.0.1',resolve);});origin='https://127.0.0.1:'+server.address().port;
  browser=await chromium.launch({headless:true,executablePath:process.env.POWERCOMMSCADA_BROWSER||'/usr/bin/google-chrome',args:['--no-sandbox']});
  const admin=await browser.newContext({ignoreHTTPSErrors:true,viewport:{width:1600,height:1100},locale:'zh-CN'}),page=await admin.newPage(),errors=[];
  page.on('pageerror',error=>errors.push(error.message));await login(page,access.username,access.password);await page.waitForURL(/\/(ops|workspaces)(?:[?#]|$)/);
  const published=await api(admin,'/api/v1/equipment/published?'+new URLSearchParams({projectId}));assert.equal(published.directory.equipment.length,117);
  const panel=await openFire(page),device=published.directory.equipment.find(row=>row.auxiliaryMonitoring.signals.some(signal=>signal.role==='fire'));
  const drawer=await openDevice(panel,device);assert.match(await drawer.textContent(),/源时间/);assert.match(await drawer.textContent(),/接收时间/);assert.match(await drawer.textContent(),/火警/);
  assert.equal(await drawer.locator('[data-action="execute-control"]').count(),0);await page.screenshot({path:path.join(artifacts,'fire-current-role.png')});evidence.checks.push('117 published devices and formal current fire role with both clocks');
  const suffix=randomBytes(5).toString('hex'),userId='fire-reader-'+suffix,username='firereader'+suffix,roleId='fire-role-'+suffix,bindingId='fire-binding-'+suffix,temporary=randomBytes(22).toString('hex'),password=randomBytes(24).toString('hex');
  const iam=body=>mutateIdentityOnce({context:admin,origin,projectId,record:value=>{(evidence.identitySetup||=[]).push(value);save();}},body);
  const currentScope=()=>waitScopeReady({context:admin,origin,projectId,revisionId:published.revisionId,record:value=>{(evidence.currentScopes||=[]).push(value);save();}});
  await iam({operation:'createUser',user:{userId,username,displayName:'消防临时只读验收员',enabled:true},password:temporary});
  await iam({operation:'createRole',role:{roleId,name:'消防明确只读验收',permissions:['workspace.ops.enter','project.read','screen.view','equipment.read','point.read','history.read','event.read','alarm.read'],delegablePermissions:[],enabled:true}});
  const binding=await iam({operation:'createBinding',binding:{bindingId,subjectType:'human_user',subjectId:userId,roleId,scopeType:'project',scopeId:projectId,validFrom:'',validUntil:'',enabled:true}});await currentScope();
  const reader=await browser.newContext({ignoreHTTPSErrors:true}),readerPage=await reader.newPage();try{
    await login(readerPage,username,temporary);await changePasswordOnce(readerPage,temporary,password);
    await login(readerPage,username,password);await readerPage.waitForURL(/\/(ops|workspaces)(?:[?#]|$)/);await currentScope();const readerPanel=await openFire(readerPage);await openDevice(readerPanel,device);
    const fields=Object.fromEntries(['bindingId','subjectType','subjectId','roleId','scopeType','scopeId','validFrom','validUntil'].map(key=>[key,binding[key]]));await iam({operation:'updateBinding',expectedRowVersion:binding.rowVersion,binding:{...fields,enabled:false}});
    await until(()=>readerPanel.locator('.aux-monitoring-detail').count(),count=>count===0,'current revocation clears the existing fire drawer');
    const denied=await reader.request.get(origin+'/api/v1/equipment/published?'+new URLSearchParams({projectId}));assert.ok([401,403].includes(denied.status()));evidence.revokedRead={status:denied.status(),code:(await denied.json()).code};
    await readerPage.screenshot({path:path.join(artifacts,'fire-permission-revoked.png')});evidence.checks.push('independent human revocation clears the existing fire view and rejects new reads');
  }finally{await reader.close();}
  await currentScope();
  for(const flag of ['enabled','protocolEnabled','automaticProtocolEnabled','protocolReleaseEnabled'])assert.equal(read('server.json').control[flag],false);
  const target=await admin.request.get(origin+'/api/v1/control/published-targets?'+new URLSearchParams({projectId}));assert.equal(target.status(),404);
  assert.doesNotMatch(fs.readFileSync(path.join(root,'simulator.log'),'utf8'),/UNEXPECTED_CONTROL|COMMAND_FRAME|CONTROL_FRAME/);
  assert.deepEqual(errors,[]);evidence.controlFrames=0;evidence.completedAt=new Date().toISOString();save();console.log('PASS: formal fire role, independent read-only revocation and zero control frames');await admin.close();
}catch(error){evidence.failure={message:error.message};save();throw error;}finally{if(browser)await browser.close();for(const socket of sockets)socket.destroy();if(server)await new Promise(resolve=>server.close(resolve));}})().catch(error=>{console.error(error.stack||error);process.exitCode=1;});
