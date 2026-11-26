const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),os=require('node:os'),http=require('node:http');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require('playwright');
const root=path.resolve(__dirname,'../../web');
(async()=>{
 const temporary=fs.mkdtempSync(path.join(os.tmpdir(),'two-business-pages-')),evidence=path.resolve(process.argv[2]||'/tmp/powercomm-two-business-pages');fs.mkdirSync(evidence,{recursive:true});
 let browser,server;const measurements=[];
 try{
  await build({stdin:{contents:`import React,{useState,useEffect} from 'react';import {createRoot} from 'react-dom/client';import {createPortal} from 'react-dom';import {WorkspaceNavigation} from './app/WorkspaceNavigation.jsx';import {RealtimeDataWorkspace} from './features/data/RealtimeDataWorkspace.jsx';import {DiagnosticsWorkspace} from './features/diagnostics/DiagnosticsWorkspace.jsx';import './app/app-shell.css';import './features/common/workspace-ui.css';import './app/management-theme.css';import './app/central-theme.css';import './app/central-navigation.css';import './app/central-unified.css';import './hosts/scada/scada.css';import './shared/ui/controls.css';
const business=new URLSearchParams(location.search).get('business'),localForward=business==='forward';window.fixture={denied:false,failed:false,directoryFailed:false};
function App(){const [view,setView]=useState('realtime'),[menu,setMenu]=useState(false),[slot,setSlot]=useState(null);useEffect(()=>{setSlot(document.getElementById('realtime-navigation-tab-slot'));},[]);const context={business,localForward,projectId:localForward?'local-project':'p',actorUserId:'fixture',csrfToken:'fixture',epoch:1,visible:true,canAudit:true,mode:'realtime',onSessionExpired:()=>{window.fixture.expired=true;}};return <div className="pc-app-shell" data-business={business}><header className="pc-brand-bar"><button type="button" className="pc-central-menu-toggle" aria-label={menu?'关闭导航':'打开导航'} onClick={()=>setMenu(!menu)}>导航</button><strong>{business==='forward'?'采集转发':'辅控'}</strong></header><div className="pc-workspace-layout"><WorkspaceNavigation id="workspace-navigation" business={business} items={[{id:'ops',label:'实时数据',path:'/ops',group:'runtime'},{id:'logs',label:'日志与事件',path:'/diagnostics',group:'maintenance'}]} modules={[]} path={view==='logs'?'/diagnostics':'/ops'} mobileOpen={menu} onMobileNavigate={()=>setMenu(false)} onNavigate={to=>setView(to==='/diagnostics'?'logs':'realtime')}><div id="scada-engineering-navigation-slot">{Array.from({length:20},(_,i)=><button type="button" key={i}>配置入口 {i+1}</button>)}</div></WorkspaceNavigation><main className="pc-workspace-main">{view==='logs'?<DiagnosticsWorkspace context={context}/>:<RealtimeDataWorkspace context={context}/>}</main></div>{slot&&createPortal(<button id="ops-tab-realtime" type="button" onClick={()=>{setView('realtime');dispatchEvent(new Event('powercomm:forward-runtime-overview'));}}>实时数据</button>,slot)}</div>};createRoot(document.getElementById('root')).render(<App/>);`,resolveDir:root,loader:'jsx'},bundle:true,outfile:path.join(temporary,'app.js'),format:'esm',loader:{'.svg':'dataurl'},external:['/assets/*'],logLevel:'silent'});
  server=http.createServer((req,res)=>{const url=new URL(req.url,'http://fixture');if(['/app.js','/app.css'].includes(url.pathname)){res.setHeader('content-type',url.pathname.endsWith('.css')?'text/css':'text/javascript');res.end(fs.readFileSync(path.join(temporary,url.pathname)));}else{res.setHeader('content-type','text/html');res.end('<meta name="viewport" content="width=device-width,initial-scale=1"><link rel="stylesheet" href="/app.css"><div id="root"></div><script type="module" src="/app.js"></script>');}});
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  for(const business of ['forward','auxiliary']){
   const page=await browser.newPage({viewport:{width:1366,height:768},hasTouch:true}),errors=[],writes=[];page.setDefaultTimeout(10000);page.on('pageerror',e=>errors.push(e.message));
   const revision=business==='forward'?'local-g1':'r',node=business==='forward'?'local-node':'n',channelKey=Buffer.from(JSON.stringify([node,'c'])).toString('base64url');
   const channel={id:'c',name:'公共采集通道',enabled:true,protocol:'iec104',address:'192.0.2.10',port:2404,commonAddress:1};
   const audit={auditId:'101',projectId:'p',actorId:'fixture',action:'iam.user.update',subjectType:'human_user',subjectId:'target-user',outcome:'success',occurredAt:'2026-11-26T03:00:00.000Z',moduleId:'identity',categories:['operation'],level:'info',details:{displayName:'夹具核对'},context:{requestId:'request-1'},stableId:'audit-101',payloadSha256:'a'.repeat(64)};
   await page.route('**/api/**',async route=>{
    const request=route.request(),url=new URL(request.url()),state=await page.evaluate(()=>window.fixture);
    if(request.method()!=='GET'){writes.push(url.pathname);return route.fulfill({status:403,json:{message:'夹具禁止写入'}});}
    if(state.directoryFailed&&['/api/forward-local/v1/directory','/api/v1/runtime/catalog/projects'].includes(url.pathname))return route.fulfill({status:503,json:{message:'夹具工程目录读取失败'}});
    const configuration={schemaVersion:1,channels:[channel],destinations:[],mappingCounts:{},pointCounts:{c:0}};
    const local={schemaVersion:1,ok:true,instanceId:'fixture-instance',generation:'1',sha256:'a'.repeat(64)};
    if(url.pathname==='/api/forward-local/v1/directory')return route.fulfill({json:{...local,configuration}});
    if(url.pathname==='/api/forward-local/v1/channels')return route.fulfill({json:{...local,channels:[{id:'c',state:'connecting'}]}});
    if(url.pathname==='/api/forward-local/v1/status')return route.fulfill({json:{...local,runtimeState:'running',buffers:{soeEpoch:'epoch-1',soeFirst:'1'}}});
    if(url.pathname==='/api/forward-local/v1/diagnostics')return state.failed?route.fulfill({status:503,json:{message:'夹具读取失败'}}):route.fulfill({json:{entries:[{time:'2026-11-26T03:00:00.000Z',level:'info',category:'integration.forward',message:'公共日志核对'}],dropped:'2'}});
    if(url.pathname==='/api/forward-local/v1/events')return route.fulfill({json:{...local,points:[{sequence:'1',pointId:'p1',description:'事件原文'}],droppedEvents:'3'}});
    if(url.pathname==='/api/v1/projects')return route.fulfill({json:{schemaVersion:'1',projects:[{projectId:'p',name:'夹具工程',activeRevisionId:'r',status:'active'}],nextAfterProjectId:null}});
    if(url.pathname==='/api/v1/runtime/catalog/projects')return route.fulfill({json:{schemaVersion:1,purpose:'realtime',projects:[{projectId:'p',name:'夹具工程',status:'active',activeRevisionId:'r'}],nextAfterProjectId:null}});
    if(url.pathname==='/api/v1/runtime/catalog/channels')return route.fulfill({json:{schemaVersion:1,purpose:'realtime',projectId:'p',activeRevisionId:revision,channels:[{channelKey,nodeId:node,channelId:'c',name:channel.name,archived:false}],nextAfterChannelKey:null}});
    if(url.pathname==='/api/v1/forwarding/published')return route.fulfill({json:{schemaVersion:1,projectId:'p',revisionId:'r',revisionRowVersion:'1',configurationRowVersion:'1',contentSha256:'a'.repeat(64),configuration:{schemaVersion:2,projectId:'p',destinations:[],mappings:[],iec104Ranges:[]}}});
    if(url.pathname==='/api/v1/iam/administration'){
     const section=url.searchParams.get('section'),base={schemaVersion:1,projectId:'p',nextAfter:'',throughAuditId:section==='audit'?'101':'',availableActions:['listAudit','exportAudit']};
     if(state.denied)return route.fulfill({status:403,json:{message:'夹具日志权限已撤销'}});
     return route.fulfill({json:section==='capabilities'?base:{...base,audit:[audit]}});
    }
    return route.fulfill({status:404,json:{message:'夹具没有可核验的运行观测'}});
   });
   await page.goto(`http://127.0.0.1:${server.address().port}/?business=${business}`);
   await page.getByRole('region',{name:'通道详情表',exact:true}).waitFor();await page.getByRole('button',{name:'查看公共采集通道点表',exact:true}).waitFor();
   assert.equal(await page.getByLabel('运行总览',{exact:true}).isVisible(),true);assert.equal(await page.locator('.pc-navigation-clock').count(),1);
   await page.locator('.pc-navigation-scroll').evaluate(el=>{el.scrollTop=el.scrollHeight;});
   assert.ok(await page.locator('.pc-navigation-clock').evaluate(el=>{const r=el.getBoundingClientRect();return r.top>=0&&r.bottom<=innerHeight+1;}));
   await page.screenshot({path:path.join(evidence,`${business}-overview-1366.png`)});
   await page.locator('.pc-navigation-scroll').evaluate(el=>{el.scrollTop=0;});await page.getByRole('link',{name:'日志与事件',exact:true}).click();
   await page.locator('.pc-log-records tbody tr').first().waitFor();
   await page.locator('.pc-log-records tbody tr').filter({hasText:business==='forward'?'公共日志核对':'修改账号'}).first().waitFor();
   assert.deepEqual(await page.locator('.pc-log-records thead th').allTextContents(),['时间（北京）','等级','来源 / 动作','内容 / 对象','详情']);
   assert.equal(await page.locator('.pc-log-records table').count(),1);
   await page.getByText('查看详情',{exact:true}).click();
   if(business==='forward'){assert.ok(await page.getByText('2026-11-26T03:00:00.000Z',{exact:true}).isVisible());await page.getByRole('tab',{name:'事件',exact:true}).click();await page.getByText('事件序号 1',{exact:true}).waitFor();await page.getByText('查看详情',{exact:true}).click();await page.getByText(/事件原文/).waitFor();await page.getByRole('tab',{name:'运行日志',exact:true}).click();await page.getByText('公共日志核对',{exact:true}).waitFor();}
   else{
    await page.getByText('审计标识、载荷摘要与原始详情',{exact:true}).click();await page.getByText('夹具核对',{exact:true}).first().waitFor();
    const [download]=await Promise.all([page.waitForEvent('download'),page.getByRole('button',{name:'导出 CSV',exact:true}).click()]);
    assert.match(fs.readFileSync(await download.path(),'utf8'),/夹具核对/);await download.delete();
   }
   for(const [width,height] of [[1920,1080],[1366,768],[390,844]]){
    await page.setViewportSize({width,height});assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1));
    const metrics=await page.locator('.pc-log-records').evaluate(el=>{const t=el.querySelector('table'),s=getComputedStyle(t.querySelector('th'));return {tableWidth:Math.round(t.getBoundingClientRect().width),columns:t.querySelectorAll('thead th').length,font:s.fontSize,layout:getComputedStyle(t).tableLayout,verticalAlign:getComputedStyle(t.querySelector('td')).verticalAlign};});
    assert.ok(metrics.tableWidth>=820);assert.equal(metrics.layout,'fixed');assert.equal(metrics.verticalAlign,'top');measurements.push({business,width,...metrics});
    await page.screenshot({path:path.join(evidence,`${business}-logs-${width}.png`)});
   }
   await page.setViewportSize({width:1366,height:768});await page.evaluate(()=>document.documentElement.style.zoom='2');assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1));await page.screenshot({path:path.join(evidence,`${business}-logs-css200.png`)});await page.evaluate(()=>document.documentElement.style.zoom='');
   if(business==='forward'){await page.evaluate(()=>window.fixture.failed=true);await page.getByRole('button',{name:'刷新当前列表',exact:true}).click();await page.getByText('读取运行日志失败。',{exact:true}).waitFor();assert.equal(await page.getByText('公共日志核对',{exact:true}).count(),0);}
   else{await page.evaluate(()=>window.fixture.denied=true);await page.getByRole('button',{name:'查询',exact:true}).click();await page.getByText('夹具日志权限已撤销',{exact:true}).waitFor();assert.equal(await page.locator('.pc-log-records').count(),0);}
   await page.evaluate(()=>window.fixture.directoryFailed=true);await page.locator('#ops-tab-realtime').click();
   await page.locator('.pc-project-empty [role="alert"]').waitFor();await page.screenshot({path:path.join(evidence,`${business}-directory-error.png`)});
   await page.evaluate(()=>window.fixture.directoryFailed=false);await page.getByRole('button',{name:'重新读取工程状态',exact:true}).click();
   await page.getByRole('region',{name:'通道详情表',exact:true}).waitFor();
   await page.setViewportSize({width:390,height:844});await page.getByRole('button',{name:'打开导航',exact:true}).tap();assert.ok(await page.locator('.pc-navigation-clock').isVisible());await page.getByRole('link',{name:'日志与事件',exact:true}).focus();await page.keyboard.press('Escape');assert.equal(await page.locator('#workspace-navigation').getAttribute('class').then(value=>value.includes('pc-app-navigation--mobile-open')),false);
   assert.deepEqual(errors,[]);assert.deepEqual(writes,[]);await page.close();console.log(`PASS ${business}: common navigation, overview, logs, source details, failure/permission, directory retry, three viewports and CSS200`);
  }
  for(const width of [1920,1366,390]){const [a,b]=measurements.filter(row=>row.width===width);assert.equal(a.columns,b.columns);assert.equal(a.font,b.font);assert.equal(a.tableWidth,b.tableWidth);}
  fs.writeFileSync(path.join(evidence,'measurements.json'),JSON.stringify(measurements,null,2));
 }finally{
  if(browser)for(const context of browser.contexts())for(const page of context.pages()){await page.screenshot({path:path.join(evidence,'failure.png')}).catch(()=>{});fs.writeFileSync(path.join(evidence,'failure.txt'),await page.locator('body').innerText().catch(()=>''));}
  await browser?.close();if(server)await new Promise(resolve=>server.close(resolve));fs.rmSync(temporary,{recursive:true,force:true});
 }
})().catch(error=>{console.error(error);process.exitCode=1;});
