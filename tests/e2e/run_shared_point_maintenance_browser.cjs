#!/usr/bin/env node
// Shared production components; all API responses and writes are isolated fixtures.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),http=require('node:http'),os=require('node:os');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require('playwright');
const root=path.resolve(__dirname,'../..');
(async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'shared-point-maintenance-'));let server,browser;
 try{
  fs.writeFileSync(path.join(dir,'entry.jsx'),`import React from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import {ProjectSetup} from ${JSON.stringify(path.join(root,'web/workspaces/engineering/ProjectSetup.jsx'))};
import ${JSON.stringify(path.join(root,'web/app/app-shell.css'))};
import ${JSON.stringify(path.join(root,'web/app/management-theme.css'))};
import ${JSON.stringify(path.join(root,'web/app/central-theme.css'))};
import ${JSON.stringify(path.join(root,'web/app/central-unified.css'))};
import ${JSON.stringify(path.join(root,'web/hosts/scada/scada.css'))};
import ${JSON.stringify(path.join(root,'web/workspaces/engineering/engineering.css'))};
import ${JSON.stringify(path.join(root,'web/shared/ui/controls.css'))};
const business=new URLSearchParams(location.search).get('business'),editable=!location.search.includes('readonly');
document.querySelector('.pc-app-shell').dataset.business=business;
const pointContext={projectId:'project',csrfToken:'fixture',epoch:1,editable,onChanged(){},onSessionExpired(){}};
createRoot(document.getElementById('root')).render(<ProjectSetup context={{business,visible:true,revisionId:'draft',epoch:1,csrfToken:'fixture',actorUserId:'fixture',pointContext,project:{projectId:'project',name:'隔离测试工程',status:'pending_activation'},onPendingChange(value){document.getElementById('pending').textContent=String(value);}}}/>);`);
  await build({entryPoints:[path.join(dir,'entry.jsx')],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},loader:{'.svg':'dataurl','.html':'text','.png':'dataurl'},logLevel:'silent'});
  server=http.createServer((req,res)=>{
   const name=new URL(req.url,'http://localhost').pathname;
   if(['/app.js','/app.css'].includes(name)){res.setHeader('content-type',name.endsWith('.js')?'application/javascript':'text/css');res.end(fs.readFileSync(path.join(dir,name)));}
   else {res.setHeader('content-type','text/html; charset=utf-8');res.end('<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><link rel="stylesheet" href="/app.css"><div class="pc-app-shell"><main class="pc-workspace-main"><div class="scada-workspace"><div id="root"></div></div></main></div><output id="pending" hidden></output><script src="/app.js"></script>');}
  });
  await new Promise((resolve,reject)=>server.once('error',reject).listen(0,'127.0.0.1',resolve));
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  for(const business of ['forward','auxiliary','central']){
   const page=await browser.newPage({viewport:{width:1366,height:768}}),errors=[],writes=[],reads=[];
   page.setDefaultTimeout(10000);page.on('pageerror',error=>{errors.push(error.message);console.error('PAGE ERROR:',error.message);});
   let version=1,conflict=false,deleteMode='',setupUnavailable=true;
   const rows=Array.from({length:101},(_,i)=>({pointId:`p-${String(i).padStart(3,'0')}`,name:`测试点${i}`,type:'analog',unit:'kV',rowVersion:'1',iec104Inputs:[{bindingId:`b-${i}`,channelId:i<100?'channel-a':'channel-b',ioa:1001+i,typeId:13,enabled:true}],historyPolicy:null}));
   await page.route('**/api/**',async route=>{
    const request=route.request(),url=new URL(request.url()),identity={schemaVersion:'1',projectId:'project',revisionId:'draft'};
    let body,status=200;
    if(url.pathname==='/api/v1/engineering/setup'){
     if(setupUnavailable){status=503;body={message:'隔离采集配置读取失败'};}
     else body={...identity,revisionRowVersion:String(version),setupRowVersion:'1',nodeIds:[],projectName:'隔离测试工程',setup:{schemaVersion:1,projectId:'project',scheme:business,sources:[{channelId:'channel-a',name:'通道甲',files:[]},{channelId:'channel-b',name:'通道乙',files:[]}],drawings:[],resolutions:{}}};
    }
    else if(url.pathname==='/api/v1/draft-points/list'){
     reads.push(Object.fromEntries(url.searchParams));
     const channel=url.searchParams.get('channelId'),text=url.searchParams.get('text')||'',after=url.searchParams.get('afterPointId')||'';
     const filtered=rows.filter(p=>(!channel||p.iec104Inputs.some(i=>i.channelId===channel))&&(!text||p.name.includes(text)||p.pointId.includes(text))).sort((a,b)=>a.pointId.localeCompare(b.pointId));
     if(url.searchParams.has('page')){
      const size=Number(url.searchParams.get('limit')||50),totalPages=Math.max(1,Math.ceil(filtered.length/size)),pageNumber=url.searchParams.get('page')==='last'?totalPages:Math.min(Number(url.searchParams.get('page')),totalPages),offset=(pageNumber-1)*size,points=filtered.slice(offset,offset+size);
      if(url.searchParams.has('expectedRevisionRowVersion')&&url.searchParams.get('expectedRevisionRowVersion')!==String(version)){status=409;body={code:'DRAFT_POINT_CONFLICT',message:'草稿版本已变化'};}
      else body={...identity,revisionRowVersion:String(version),points,pageNumber,pageSize:size,totalPages,totalCount:filtered.length,afterPointId:offset?filtered[offset-1].pointId:null,nextAfterPointId:pageNumber<totalPages?points.at(-1).pointId:null};
     }else {const remaining=filtered.filter(p=>p.pointId>after);body={...identity,revisionRowVersion:String(version),points:remaining.slice(0,50),nextAfterPointId:remaining.length>50?remaining[49].pointId:null};}

    }else if(url.pathname==='/api/v1/draft-points'&&request.method()==='GET'){
     const point=rows.find(p=>p.pointId===url.searchParams.get('pointId'));status=point?200:404;body=point?{...identity,...point}:{message:'原点位不存在'};
    }else if(url.pathname==='/api/v1/draft-points'&&['PUT','POST','DELETE'].includes(request.method())){
     const value=request.postDataJSON();writes.push({method:request.method(),value});
     assert.equal(request.headers()['x-csrf-token'],'fixture');assert.equal(value.expectedRevisionRowVersion,String(version));
     if(request.method()==='DELETE'&&deleteMode==='referenced'){status=409;body={code:'DRAFT_POINT_REFERENCED',message:'点位仍被转发配置引用'};}
     else if(conflict){status=409;body={code:'DRAFT_POINT_CONFLICT',message:'隔离版本冲突'};}
     else{
      const index=rows.findIndex(p=>p.pointId===value.pointId),previous=rows[index];
      if(previous)assert.equal(value.expectedPointRowVersion,previous.rowVersion);
      version++;
      if(request.method()==='DELETE'){rows.splice(index,1);body={...identity,pointId:value.pointId,deleted:true,revisionRowVersion:String(version)};if(deleteMode==='unknown'){status=503;body={message:'删除结果未知'};}}
      else{const point={pointId:value.pointId,name:value.name,type:value.type,unit:value.unit,iec104Inputs:value.iec104Inputs,historyPolicy:value.historyPolicy,rowVersion:String(Number(previous?.rowVersion||0)+1)};if(index<0)rows.push(point);else rows[index]=point;body={...identity,...point};}
     }
    }else{status=404;body={message:'隔离夹具未提供此接口'};}
    await route.fulfill({status,json:body});
   });
   await page.goto(`http://127.0.0.1:${server.address().port}/?business=${business}`);
   await page.getByRole('region',{name:'采集配置读取失败',exact:true}).waitFor();assert.equal(await page.getByText('还没有采集通道',{exact:true}).count(),0,'read failure must not appear as an empty configuration');
   assert.equal(await page.getByRole('button',{name:'采集点维护',exact:true}).count(),0);assert.equal(writes.length,0);setupUnavailable=false;
   await page.getByRole('button',{name:'重新读取采集配置',exact:true}).click();
   await page.getByRole('button',{name:'采集点维护',exact:true}).click();
   const maintenance=page.getByRole('region',{name:'采集点维护',exact:true});
   await maintenance.getByRole('button',{name:'测试点0',exact:true}).waitFor();
   assert.equal(await maintenance.locator('tbody tr').count(),50);
   await maintenance.getByLabel('搜索完整点表').fill('测试点');await maintenance.getByRole('button',{name:'搜索',exact:true}).click();
   await maintenance.getByRole('button',{name:'下一页',exact:true}).click();await maintenance.getByRole('button',{name:'测试点50',exact:true}).waitFor();assert.equal(reads.at(-1).text,'测试点','paging preserves full-table search');
   await maintenance.getByLabel('搜索完整点表').fill('测试点100');await maintenance.getByLabel('搜索完整点表').press('Enter');
   await maintenance.getByRole('button',{name:'测试点100',exact:true}).waitFor();assert.equal(await maintenance.locator('tbody tr').count(),1);
   assert.equal(reads.at(-1).text,'测试点100');assert.equal(reads.at(-1).afterPointId,undefined,'search resets the page cursor');
   await maintenance.getByRole('button',{name:'通道甲',exact:true}).click();await maintenance.getByRole('button',{name:'测试点0',exact:true}).waitFor();
   assert.equal(reads.at(-1).channelId,'channel-a');
   await maintenance.getByRole('button',{name:'编辑测试点0',exact:true}).click();
   const editor=maintenance.locator('.ps-compact-point-editor');await editor.getByLabel('点名称',{exact:true}).fill('共用编辑成功');
   assert.equal(await page.locator('#pending').innerText(),'true');assert.equal(await page.getByRole('button',{name:'采集配置',exact:true}).isDisabled(),true);
   await editor.getByRole('button',{name:'保存',exact:true}).click();await maintenance.getByRole('button',{name:'共用编辑成功',exact:true}).waitFor();
   assert.equal(rows[0].name,'共用编辑成功');assert.equal(writes.at(-1).method,'PUT');
   await maintenance.getByRole('button',{name:'参考共用编辑成功插入点',exact:true}).click();assert.equal(await editor.getByLabel('点类型',{exact:true}).inputValue(),'analog');assert.equal(await editor.getByLabel('采集地址（IOA）').inputValue(),'');assert.equal(await editor.getByLabel('单位（选填）').inputValue(),'kV');await editor.getByRole('button',{name:'取消',exact:true}).click();
   await maintenance.getByRole('button',{name:'添加点',exact:true}).click();
   await editor.getByLabel('点名称',{exact:true}).fill('共用新增点');assert.equal(await editor.getByText('通道甲',{exact:true}).count(),1);assert.equal(await editor.getByLabel('所属通道').count(),0);
   await editor.getByLabel('采集地址（IOA）').fill('9999');assert.equal(await editor.getByText('IEC 104 · TI 1',{exact:true}).count(),1);
   await editor.getByRole('button',{name:'保存',exact:true}).click();await editor.waitFor({state:'detached'});
   await maintenance.getByLabel('搜索完整点表').fill('共用新增点');await maintenance.getByLabel('搜索完整点表').press('Enter');await maintenance.getByRole('button',{name:'共用新增点',exact:true}).waitFor();
   assert.equal(writes.at(-1).method,'POST');
   deleteMode='referenced';await maintenance.getByRole('button',{name:'删除共用新增点',exact:true}).click();await page.getByRole('button',{name:'确认删除',exact:true}).click();
   await page.getByRole('dialog').getByText('点位仍被转发配置引用',{exact:true}).waitFor();assert.equal(rows.some(p=>p.name==='共用新增点'),true);await page.getByRole('dialog').getByRole('button',{name:'关闭',exact:true}).last().click();
   deleteMode='unknown';await maintenance.getByRole('button',{name:'删除共用新增点',exact:true}).click();await page.getByRole('button',{name:'确认删除',exact:true}).click();
   await page.getByRole('button',{name:'按原点位 ID 核对',exact:true}).waitFor();const deleteCount=writes.filter(w=>w.method==='DELETE').length;
   assert.equal(await page.getByRole('button',{name:'确认删除',exact:true}).count(),0,'unknown results cannot be blindly retried');
   await page.getByRole('button',{name:'按原点位 ID 核对',exact:true}).click();await page.getByRole('dialog').getByText('当前未读到原点位；请重新读取草稿核对，不能据此判断是哪次请求造成的。',{exact:true}).waitFor();
   assert.equal(writes.filter(w=>w.method==='DELETE').length,deleteCount,'readback issues no repeated delete');await page.getByRole('dialog').getByRole('button',{name:'关闭',exact:true}).last().click();
   await page.getByRole('dialog').waitFor({state:'detached'});assert.equal(rows.some(p=>p.name==='共用新增点'),false);assert.equal(writes.at(-1).method,'DELETE');deleteMode='';
   await maintenance.getByLabel('搜索完整点表').fill('');await maintenance.getByLabel('搜索完整点表').press('Enter');await maintenance.getByRole('button',{name:'共用编辑成功',exact:true}).waitFor();
   await maintenance.getByRole('button',{name:'编辑共用编辑成功',exact:true}).click();await editor.getByLabel('点名称',{exact:true}).fill('冲突保留输入');conflict=true;
   await editor.getByRole('button',{name:'保存',exact:true}).click();await maintenance.getByText('草稿或点位已被修改，编辑内容已保留。请重新读取并核对后再保存。',{exact:true}).first().waitFor();
   assert.equal(await editor.getByLabel('点名称',{exact:true}).inputValue(),'冲突保留输入');assert.equal(await editor.getByRole('button',{name:'保存',exact:true}).isDisabled(),true);
   await editor.getByRole('button',{name:'取消',exact:true}).click();conflict=false;
   await maintenance.getByRole('button',{name:'重新读取点表',exact:true}).click();await maintenance.getByRole('button',{name:'共用编辑成功',exact:true}).waitFor();
   for(const [width,height] of [[1920,1080],[1366,768],[390,844]]){
    await page.setViewportSize({width,height});assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),business+' fits '+width);
    if(process.env.SHARED_UI_CAPTURE_DIR){fs.mkdirSync(process.env.SHARED_UI_CAPTURE_DIR,{recursive:true});await page.screenshot({path:path.join(process.env.SHARED_UI_CAPTURE_DIR,`${business}-point-maintenance-${width}.png`),fullPage:true});}
   }
   await page.setViewportSize({width:1366,height:768});await page.evaluate(()=>document.body.style.zoom='2');assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),business+' fits 200%');
   const writeCount=writes.length;await page.goto(`http://127.0.0.1:${server.address().port}/?business=${business}&readonly`);
   await page.getByRole('button',{name:'采集点维护',exact:true}).click();await maintenance.getByRole('button',{name:'添加点',exact:true}).waitFor();
   assert.equal(await maintenance.getByRole('button',{name:'添加点',exact:true}).isDisabled(),true);assert.equal(writes.length,writeCount);
   assert.deepEqual(errors,[]);await page.close();console.log(`PASS ${business}: shared point maintenance, full search/paging/channel, CRUD, conflict, pending/readonly guards, responsive layout`);
  }
 }finally{await browser?.close();if(server?.listening)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
