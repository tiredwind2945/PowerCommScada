#!/usr/bin/env node
// Isolated page fixture checks the real DataBrowser's navigation and request filters.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),http=require('node:http'),os=require('node:os');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require(require.resolve('playwright',{paths:[__dirname]}));
const root=path.resolve(__dirname,'../..');
(async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'forward-channel-pages-'));let server,browser;
 try {
  fs.writeFileSync(path.join(dir,'entry.jsx'),`import React from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import {DataBrowser} from ${JSON.stringify(path.join(root,'web/features/data/DataBrowser.jsx'))};
import {WorkspaceNavigation} from ${JSON.stringify(path.join(root,'web/app/WorkspaceNavigation.jsx'))};
createRoot(document.getElementById('root')).render(<><WorkspaceNavigation items={[{id:'ops',path:'/ops',label:'运行监控'}]} modules={[]} path='/ops' business='forward' onNavigate={()=>{}}/><DataBrowser context={{business:'forward',mode:'realtime',visible:true,singleProject:true,actorUserId:'fixture',projectId:'p',projectName:'项目',activeRevisionId:'r',onSessionExpired:()=>{}}}/></>);`);
  await build({entryPoints:[path.join(dir,'entry.jsx')],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',loader:{'.css':'empty','.svg':'text','.png':'dataurl','.html':'text'},define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},logLevel:'silent'});
  server=http.createServer((req,res)=>{if(req.url==='/app.js'){res.setHeader('content-type','application/javascript');res.end(fs.readFileSync(path.join(dir,'app.js')));}else res.end('<div id="root"></div><script src="/app.js"></script>');});
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  const page=await browser.newPage(),requests=[],errors=[];let fingerprint='a'.repeat(64);page.on('pageerror',error=>errors.push(error.message));
  const key=(node,channel)=>Buffer.from(JSON.stringify([node,channel])).toString('base64url');
  const channels=['a','b'].map(channel=>({channelKey:key('node',channel),nodeId:'node',channelId:channel,name:'通道 '+channel,archived:false})).sort((a,b)=>a.channelKey<b.channelKey?-1:a.channelKey>b.channelKey?1:0);
  const points=['a','b'].flatMap(channel=>Array.from({length:125},(_,i)=>({pointId:`${channel}-${String(i).padStart(3,'0')}`,name:`${channel}点${i}`,unit:'',valueKind:'single_point',metadataRevisionId:'r',metadataUnavailable:false,sourceStatus:'active',sources:[{nodeId:'node',channelId:channel,bindingId:`${channel}-${i}`,enabled:true}],canReadRealtime:false,canReadHistory:false,historySources:[],historyRecording:'unsupported'})));
  const destination={destinationId:'out',name:'上级',nodeId:'node',enabled:true,protocol:'iec104Server',qualityLossPolicy:'allowWithDiagnostic',sendPolicy:{mode:'onChange',deadband:0,intervalMs:1000,durable:false},iec104Server:{listenAddress:'127.0.0.1',port:2404,commonAddress:1,maximumConnections:4,independentSessions:true,interrogationEnabled:true,clockSynchronizationEnabled:false,stationTimeZone:'UTC'}};
  const configuration={schemaVersion:2,projectId:'p',destinations:[destination],mappings:[],iec104Ranges:[]};
  await page.route('**/api/**',async route=>{
    const url=new URL(route.request().url()),fields=url.searchParams;requests.push(url.pathname+'?'+fields);
    if(url.pathname==='/api/v1/runtime/catalog/projects')return route.fulfill({json:{schemaVersion:1,purpose:'realtime',projects:[{projectId:'p',name:'项目',status:'active',activeRevisionId:'r'}],nextAfterProjectId:null}});
    if(url.pathname==='/api/v1/runtime/catalog/channels')return route.fulfill({json:{schemaVersion:1,purpose:'realtime',projectId:'p',activeRevisionId:'r',channels,nextAfterChannelKey:null}});
    if(url.pathname==='/api/v1/runtime/catalog/points'){
      let selected=points.filter(point=>(!fields.get('channelKey')||key('node',point.sources[0].channelId)===fields.get('channelKey'))&&(!fields.get('destinationId')||point.pointId.startsWith('b-'))&&(!fields.get('q')||point.name.includes(fields.get('q'))));
      if(fields.get('afterPointId'))selected=selected.slice(selected.findIndex(p=>p.pointId===fields.get('afterPointId'))+1);
      const limit=Number(fields.get('limit')||100),rows=selected.slice(0,limit);return route.fulfill({json:{schemaVersion:1,purpose:'realtime',projectId:'p',activeRevisionId:'r',indexFingerprint:fingerprint,points:fields.get('indexOnly')==='1'?rows.map(({pointId})=>({pointId})):rows,nextAfterPointId:selected.length>limit?rows.at(-1).pointId:null}});
    }
    if(url.pathname==='/api/v1/forwarding/published')return route.fulfill({json:{schemaVersion:1,projectId:'p',revisionId:'r',revisionRowVersion:'1',configurationRowVersion:'1',contentSha256:'a'.repeat(64),configuration}});
    if(url.pathname==='/api/v1/forwarding/runtime')return route.fulfill({json:{schemaVersion:1,projectId:'p',revisionId:'r',nodes:[]}});
    return route.fulfill({status:404,json:{message:'not in fixture'}});
  });
  await page.goto(`http://127.0.0.1:${server.address().port}/`);
  try {
    await page.getByRole('button',{name:'通道 b，待核验',exact:true}).waitFor({timeout:6000});
    await page.getByRole('heading',{name:'运行总览'}).waitFor();
    assert.equal(requests.some(value=>value.startsWith('/api/v1/runtime/catalog/points?')),false);
    assert.equal(await page.getByRole('heading',{name:'采集实时点表'}).count(),0);
    const overview=page.locator('.pc-forward-overview');
    assert.match(await overview.innerText(),/需要关注的通道/);
    await overview.getByRole('button',{name:/通道 b/}).click();
  } catch(error) {console.error('页面:',await page.locator('body').innerText(),'请求:',requests,'页面异常:',errors);throw error;}
  await page.getByRole('button',{name:'b点0',exact:true}).waitFor();
  assert.equal(await page.getByRole('columnheader',{name:'单位',exact:true}).count(),0);
  assert.equal(await page.getByRole('row',{name:/b点0/}).locator('td').count(),7);
  assert.match(await page.getByLabel('通道信息').innerText(),/最近接收/);
  assert.equal(await page.getByText(/当前加载/).count(),0);
  assert.equal(await page.getByRole('button',{name:/本页异常巡检/}).count(),0);
  await page.getByText('第 1 页 / 共 2 页 · 125 点',{exact:true}).waitFor();
  await page.getByRole('button',{name:'通道 a，待核验',exact:true}).click();await page.getByRole('button',{name:'a点0',exact:true}).waitFor();
  await page.getByText('第 1 页 / 共 2 页 · 125 点',{exact:true}).waitFor();
  const switchMark=requests.length;await page.getByRole('button',{name:'通道 b，待核验',exact:true}).click();await page.getByRole('button',{name:'b点0',exact:true}).waitFor();
  await page.getByText('第 1 页 / 共 2 页 · 125 点',{exact:true}).waitFor();
  assert.equal(requests.slice(switchMark).some(value=>value.includes('indexOnly=1')),false,'切回通道复用索引');
  assert.equal(await page.getByText('通信概览',{exact:true}).count(),0);
  assert.equal(await page.getByRole('button',{name:'通道详情与排障'}).count(),0);
  await page.getByRole('button',{name:'通道 a，待核验',exact:true}).click({button:'right'});
  await page.getByRole('menuitem',{name:'通道详情与排障'}).click();
  assert.match(await page.getByRole('dialog').innerText(),/通道 a/);
  assert.equal(await page.getByRole('button',{name:'通道 b，待核验',exact:true}).getAttribute('aria-current'),'page');
  await page.getByRole('button',{name:'关闭排障详情'}).click();
  await page.getByRole('button',{name:'通道 b，待核验',exact:true}).focus();
  await page.keyboard.press('Shift+F10');
  await page.getByRole('menuitem',{name:'通道详情与排障'}).click();
  await page.getByRole('dialog',{name:'通道排障详情'}).waitFor();
  assert.match(await page.getByRole('dialog').innerText(),/待核验/);
  await page.getByRole('button',{name:'查看相关点位'}).click();
  await page.getByRole('button',{name:'b点0',exact:true}).waitFor();
  assert.ok(requests.some(value=>value.includes('channelKey='+encodeURIComponent(key('node','b')))));
  await page.getByRole('button',{name:'下一页点位'}).click();await page.getByRole('button',{name:'b点100',exact:true}).waitFor();
  assert.equal((await page.getByRole('row',{name:/b点100/}).locator('td').first().innerText()).trim(),'101');
  await page.getByText('第 2 页 / 共 2 页 · 125 点',{exact:true}).waitFor();
  await page.getByLabel('跳转页码').fill('1');await page.getByRole('button',{name:'跳转',exact:true}).click();await page.getByRole('button',{name:'b点0',exact:true}).waitFor();
  await page.getByLabel('跳转页码').fill('2');await page.getByRole('button',{name:'跳转',exact:true}).click();await page.getByRole('button',{name:'b点100',exact:true}).waitFor();
  await page.getByRole('button',{name:'上级，待核验',exact:true}).click();await page.getByRole('button',{name:'b点0',exact:true}).waitFor();
  assert.match(await page.getByLabel('通道信息').innerText(),/最近提交/);
  await page.getByRole('button',{name:'上级，待核验',exact:true}).click({button:'right'});
  await page.getByRole('menuitem',{name:'通道详情与排障'}).click();
  await page.getByRole('dialog').getByText('127.0.0.1:2404',{exact:true}).waitFor();
  await page.getByRole('button',{name:'关闭排障详情'}).click();
  assert.ok(requests.some(value=>value.includes('destinationId=out')));assert.equal(await page.getByRole('button',{name:'a点0',exact:true}).count(),0);
  await page.getByText('第 1 页 / 共 2 页 · 125 点',{exact:true}).waitFor();
  const reloadMark=requests.length;
  await page.reload();await page.getByRole('button',{name:'b点0',exact:true}).waitFor();await page.getByRole('button',{name:'上级，待核验',exact:true}).waitFor();
  await page.getByText('第 1 页 / 共 2 页 · 125 点',{exact:true}).waitFor();
  assert.equal(requests.slice(reloadMark).some(value=>value.includes('indexOnly=1')),false,'重新进入复用已核验索引');
  fingerprint='b'.repeat(64);const changedMark=requests.length;
  await page.getByRole('button',{name:'重新同步'}).click();await page.getByText('第 1 页 / 共 2 页 · 125 点',{exact:true}).waitFor();
  assert.ok(requests.slice(changedMark).some(value=>value.includes('indexOnly=1')),'权限指纹变化后重建索引');
  assert.equal(await page.getByRole('button',{name:'上级，待核验',exact:true}).getAttribute('aria-current'),'page');
  assert.equal(await page.getByRole('button',{name:'返回运行总览',exact:true}).count(),0);await page.getByRole('link',{name:'运行监控',exact:true}).click();await page.getByRole('heading',{name:'运行总览'}).waitFor();
  assert.equal(await page.getByRole('button',{name:'a点0',exact:true}).count(),0);
  assert.equal(requests.filter(value=>value.startsWith('/api/v1/runtime/catalog/points?')).some(value=>!value.includes('channelKey=')&&!value.includes('destinationId=')),false);
  assert.deepEqual(errors,[]);console.log('PASS: acquisition paging, destination filter, restored selection and overview');
 }finally{await browser?.close();if(server)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
