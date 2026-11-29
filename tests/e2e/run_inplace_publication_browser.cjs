#!/usr/bin/env node
// Production setup/controller and shell, with isolated HTTP evidence and no live writes.
const assert=require('node:assert/strict'),fs=require('node:fs'),os=require('node:os'),path=require('node:path'),http=require('node:http');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require('playwright');
const root=path.resolve(__dirname,'../..');
const workspaceHandoff=process.argv.includes('--workspace-handoff');
(async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'inplace-publication-'));let server,browser;
 try{
 const entry=path.join(dir,'entry.jsx');
 fs.writeFileSync(entry,`
import React from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import AppShell from ${JSON.stringify(path.join(root,'web/app/AppShell.jsx'))};
import {invalidateAuthorityViews} from ${JSON.stringify(path.join(root,'web/shared/lifecycle/authority-events.mjs'))};
import {mountScadaController} from ${JSON.stringify(path.join(root,'web/hosts/scada/controller.js'))};
import {createScadaViews} from ${JSON.stringify(path.join(root,'web/hosts/scada/views.jsx'))};
import html from ${JSON.stringify(path.join(root,'web/hosts/scada/workspace.html'))};
const mode=new URLSearchParams(location.search).get('case');
const result=window.result={writes:[],plans:[],queries:0,navigations:[],target:null,contextReads:0,mounts:0,unmounts:0,screenReads:0};
const project={projectId:'fixture',name:'测试工程',status:'pending_activation',rowVersion:'1',activeRevisionId:null};
const business=mode.startsWith('central-')?'central':mode.startsWith('auxiliary-')?'auxiliary':'forward';
const contexts={business,modules:['configuration','monitoring'],workspaces:[{id:'engineering',name:'工程配置',entryPath:'/engineering'},{id:'ops',name:'运行监控',entryPath:'/ops'}]};
const response=(body,status=200)=>new Response(JSON.stringify(body),{status});
if(mode==='authority'){
 let invalidated=false,failures=2;
 const transport=async url=>{
  if(url==='/api/v1/web/host')return response({schemaVersion:'1',webContractVersion:'1',hostKind:'scada',authKind:'sessionCookie'});
  if(url==='/api/v1/web/business')return response({schemaVersion:'1',state:'fixed',business:'forward',version:'1',writable:false,runtimeReady:true});
  if(url==='/api/v1/auth/me')return response({schemaVersion:'1',user:{userId:'user',username:'admin'},csrfToken:'csrf',authzVersion:invalidated?'2':'1'});
  if(url==='/api/v1/web/context'){result.contextReads++;if(invalidated&&failures-->0)return response({message:'temporarily busy'},503);return response({schemaVersion:'1',hostKind:'scada',configAuthority:'scadaProject',...contexts,authzVersion:invalidated?'2':'1'});}
  if(url.startsWith('/api/v1/projects'))return response({schemaVersion:'1',projects:[project],nextAfterProjectId:null});
  throw Error('unexpected shell request '+url);
 };
 function Workspace(){React.useEffect(()=>{result.mounts++;return()=>result.unmounts++;},[]);return <button onClick={()=>{invalidated=true;invalidateAuthorityViews({publicationRecovery:true});}}>模拟发布范围变化</button>;}
 const registry={hostKind:'scada',authKind:'sessionCookie',webContractVersion:'1',workspacePaths:['/engineering','/ops'],documentRoutes:['/','/login','/workspaces','/engineering','/ops','/password'],modules:['configuration','monitoring'],Workspace};
 for(const name of ['pushState','replaceState']){const original=history[name].bind(history);history[name]=(...args)=>{result.navigations.push(args[2]);return original(...args);};}
 createRoot(document.getElementById('root')).render(<AppShell registry={registry} transport={transport}/>);
}else{
 const container=document.getElementById('root');container.innerHTML=html;let api,generated=false,version='1',projectFailures=0,setupFailure=true;
 const sources=['old','new'].map(id=>({channelId:'channel-'+id,name:id==='old'?'原采集通道':'本次新增通道',nodeId:'node-1',vendor:'',protocolId:'iec104',remoteAddress:'127.0.0.1',port:2404,commonAddress:1,stationTimeZone:'Asia/Shanghai',equipmentCode:'',equipmentName:'',category:'general',stationCode:'site',stationName:'',files:[{fileId:'file-'+id,name:id+'.csv',format:'csv',contentBase64:'bmFtZSx0eXBlLGFwcA==',sha256:'a'.repeat(64),sheetName:'',headerRow:1,mapping:{},defaults:{},ioaStart:1,autoRecognize:true}]}));
 const common={schemaVersion:'1',projectId:'fixture'};
 window.fetch=async(url,options={})=>{
  const parsed=new URL(url,location.origin),pathname=parsed.pathname;
  if(options.method==='POST'){result.writes.push(pathname);await new Promise(resolve=>setTimeout(resolve,350));}
  if(pathname==='/api/v1/projects'){if(projectFailures-->0)return response({message:'busy'},503);return response({...common,projects:[project],nextAfterProjectId:null});}
  if(pathname==='/api/v1/engineering/setup'&&options.method!=='POST'){
   if(generated&&setupFailure){setupFailure=false;return response({message:'busy'},503);}
   return response({...common,revisionId:'draft',projectName:project.name,revisionRowVersion:version,setupRowVersion:version,nodeIds:['node-1'],generationInputCurrent:generated,generationCurrent:generated,channelCount:2,pointCount:20000,setup:{schemaVersion:1,projectId:'fixture',scheme:business,sources,drawings:[],resolutions:{}}});
  }
  if(pathname==='/api/v1/screens/draft'){result.screenReads++;if(mode==='central-publish')return new Promise(()=>{});return response({schemaVersion:1,projectId:'fixture',revisionId:'draft',revisionRowVersion:version,screens:[]});}
  if(pathname==='/api/v1/engineering/setup'){version='2';const body=JSON.parse(options.body);return response({...common,revisionId:'draft',operationId:body.operationId,action:'save',revisionRowVersion:version,setupRowVersion:version});}
  if(pathname==='/api/v1/engineering/plan'){const planRequest=JSON.parse(options.body);result.plans.push(planRequest);const blocked=mode==='blocked';return response({...common,...(planRequest.detail==='automatic'?{planDetail:blocked||mode==='missing-samples'?'full':'automatic'}:{}),revisionId:'draft',revisionRowVersion:version,setupRowVersion:version,ready:!blocked,issueCount:blocked?1:0,issues:blocked?[{code:'IOA_INVALID',message:'地址无效',channelId:'channel-new',fileId:'file-new',row:2,field:'ioa'}]:[],files:sources.map(s=>({fileId:s.files[0].fileId,channelId:s.channelId,excludedRows:1,sampleRows:mode==='missing-samples'?[]:[{row:2,plannedIoa:1,resultIoa:1,cells:['状态']}]})),candidates:[],channels:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64)});}
  if(pathname==='/api/v1/engineering/generate'){if(mode==='generate-failure')return response({message:'生成冲突'},409);generated=true;version='3';const body=JSON.parse(options.body);return response({...common,revisionId:'draft',operationId:body.operationId,action:'generate',revisionRowVersion:version,setupRowVersion:version});}
  throw Error('unexpected setup request '+pathname);
 };
 const task={...common,revisionId:'draft',publicationId:'publication',nodeId:'node-1',status:'pending_authorization'};
 const views=createScadaViews(container);
 views.createEngineeringWorkflow=({onProgress})=>({
  listDrafts:async()=>({activeRevisionId:project.activeRevisionId,projectRowVersion:project.rowVersion,drafts:project.activeRevisionId?[]:[{revisionId:'draft',rowVersion:version,basedOnRevisionId:null}],nextBeforeRevisionNumber:null}),readDraft:async()=>({revisionId:'draft',rowVersion:version,basedOnRevisionId:null}),restoreTask:async()=>null,
  targets:async()=>({nodes:['node-1'],channels:sources.map(s=>({channelId:s.channelId,nodeId:s.nodeId,protocolId:'iec104',enabled:true})),revisionRowVersion:version}),artifactVersions:async()=>({artifactFormat:'legacy'}),
  prepare:async()=>{onProgress('正在检查配置并准备发布…');await new Promise(resolve=>setTimeout(resolve,350));return {task,channels:sources,revisionRowVersion:version,artifactRowVersion:'1'};},
  dispatch:async()=>{result.writes.push('dispatch');},query:async()=>{result.queries++;if(result.queries<3)throw Object.assign(Error('busy'),{status:503,retryable:true});if(!window.completePublication)return {...task,status:'activating'};project.activeRevisionId='draft';project.status='active';project.rowVersion='2';projectFailures=2;return {...task,status:'completed'};}
 });
 views.updateDataBrowser=context=>{if(context.visible)result.target=context.publicationTarget;};
 const props={container,views,workspace:'engineering',visible:true,session:{user:{userId:'user'},csrfToken:'csrf'},context:contexts,onNavigate:to=>{result.navigations.push(to);api.update({...props,workspace:to.slice(1)});}};
 api=mountScadaController(props);
}
 `);
 await build({entryPoints:[entry],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',external:['/assets/*'],define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},loader:{'.html':'text','.svg':'text','.png':'dataurl'},logLevel:'silent'});
 server=http.createServer((req,res)=>{const asset=req.url==='/app.js'?'app.js':req.url==='/app.css'?'app.css':null;if(asset){res.setHeader('content-type',asset.endsWith('js')?'application/javascript':'text/css');res.end(fs.readFileSync(path.join(dir,asset)));}else{res.setHeader('content-type','text/html');res.end('<link rel="stylesheet" href="/app.css"><main id="root"></main><script src="/app.js"></script>');}});
 await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
 const url=`http://127.0.0.1:${server.address().port}`,errors=[];
 const page=await browser.newPage({viewport:{width:1366,height:900}});page.on('pageerror',error=>errors.push(error.message));
 await page.goto(url+'/?case=setup');await page.getByRole('button',{name:'保存并生效',exact:true}).click();
 const progress=page.getByRole('region',{name:'本次发布进度'});await progress.waitFor();await page.waitForFunction(()=>window.result.queries>=3);
 assert.equal(await page.locator('#engineering-setup-root').isVisible(),true);assert.equal(await page.locator('#engineering-publication-view').isVisible(),false);assert.deepEqual(await page.evaluate(()=>window.result.navigations),[]);
 if(!workspaceHandoff){
  await page.screenshot({path:'/tmp/powercomm-inplace-publication-progress.png',fullPage:true});
  await page.setViewportSize({width:390,height:844});assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth>innerWidth),false);await page.screenshot({path:'/tmp/powercomm-inplace-publication-progress-narrow.png',fullPage:true});await page.setViewportSize({width:1366,height:900});
 }
 await page.evaluate(()=>{window.completePublication=true;});await page.waitForFunction(()=>window.result.target?.channelId==='channel-new',{timeout:15000});
 const result=await page.evaluate(()=>window.result);assert.equal(result.plans[0].detail,'automatic');assert.deepEqual(result.navigations,['/ops']);assert.equal(result.target.projectId,'fixture');assert.equal(result.target.revisionId,'draft');assert.equal(result.target.nodeId,'node-1');
 assert.equal(result.writes.filter(x=>x==='dispatch').length,1);assert.equal(result.writes.filter(x=>x==='/api/v1/engineering/generate').length,1);assert.equal(result.writes.filter(x=>x==='/api/v1/engineering/setup').length,1);
 await page.goto(url+'/?case=central-publish');await page.getByRole('button',{name:'保存并生效',exact:true}).click();
 await page.waitForFunction(()=>window.result.writes.includes('dispatch'),{timeout:12000});
 assert.equal(await page.evaluate(()=>window.result.screenReads),0,'automatic publication must not wait for preview screens');
 assert.equal(await page.evaluate(()=>window.result.writes.filter(x=>x==='dispatch').length),1);
 await page.goto(url+'/?case=auxiliary-publish');await page.getByRole('button',{name:'保存并生效',exact:true}).click();
 await page.waitForFunction(()=>window.result.writes.includes('dispatch'),{timeout:12000});
 assert.equal(await page.evaluate(()=>window.result.screenReads),0,'auxiliary publication also skips optional preview reads');
 assert.equal(await page.evaluate(()=>window.result.writes.filter(x=>x==='dispatch').length),1);
 assert.equal(await page.evaluate(()=>window.result.writes.filter(x=>x==='/api/v1/engineering/setup').length),1);
 assert.equal(await page.evaluate(()=>window.result.writes.filter(x=>x==='/api/v1/engineering/generate').length),1);
 await page.evaluate(()=>{window.completePublication=true;});
 await page.waitForFunction(()=>window.result.target?.channelId==='channel-new',{timeout:15000});
 assert.deepEqual(await page.evaluate(()=>window.result.navigations),['/ops']);
 for(const business of ['forward','auxiliary','central']){
  await page.goto(url+'/?case='+business+'-publish');
  assert.equal(await page.getByRole('button',{name:'保存草稿',exact:true}).count(),0);
  await page.getByRole('button',{name:'保存并生效',exact:true}).click();
  await page.waitForFunction(()=>window.result.writes.includes('dispatch'),{timeout:12000});
  await page.evaluate(()=>{window.completePublication=true;});
  await page.waitForFunction(()=>window.result.target?.channelId==='channel-new',{timeout:15000});
  assert.deepEqual(await page.evaluate(()=>window.result.navigations),['/ops']);
  assert.equal(await page.evaluate(()=>window.result.screenReads),0);
  assert.equal(await page.evaluate(()=>window.result.writes.filter(x=>x==='dispatch').length),1);
 }

 await page.goto(url+'/?case=blocked');await page.getByRole('button',{name:'保存并生效',exact:true}).click();await page.getByText('点表和地址已保存，但有 1 项需要核对，尚未生成采集点。').waitFor();assert.equal(await page.evaluate(()=>window.result.plans[0].detail),'automatic');assert.equal(await page.evaluate(()=>window.result.writes.includes('dispatch')),false);assert.equal(await page.evaluate(()=>window.result.writes.includes('/api/v1/engineering/generate')),false);
 await page.goto(url+'/?case=missing-samples');await page.getByRole('button',{name:'保存并生效',exact:true}).click();await page.getByText('未取得完整的地址样例，请重新检查点表；尚未生成或发布。',{exact:true}).waitFor();await page.getByText('点表检查结果',{exact:false}).waitFor();assert.equal(await page.evaluate(()=>window.result.writes.includes('/api/v1/engineering/generate')),false);assert.equal(await page.evaluate(()=>window.result.writes.includes('dispatch')),false);
 await page.goto(url+'/?case=generate-failure');await page.getByRole('button',{name:'保存并生效',exact:true}).click();await page.getByText('生成冲突',{exact:false}).waitFor();assert.equal(await page.getByText('点表检查结果',{exact:false}).count(),0,'a successful compact report is never displayed as an empty full preview');assert.equal(await page.evaluate(()=>window.result.writes.includes('dispatch')),false);
 await page.getByRole('button',{name:'保存并生效',exact:true}).click();await page.waitForFunction(()=>window.result.plans.length===2);assert.equal(await page.evaluate(()=>window.result.plans[1].detail),'automatic');assert.equal(await page.evaluate(()=>window.result.writes.includes('dispatch')),false);
 if(workspaceHandoff){
  assert.deepEqual(errors,[]);
  console.log('PASS desktop simulated publication and runtime handoff for Forward, auxiliary and central.');
  return;
 }
 await page.goto(url+'/?case=authority');await page.getByRole('button',{name:'模拟发布范围变化'}).click();await page.getByRole('heading',{name:'正在同步配置与发布状态'}).waitFor();
 await page.waitForFunction(()=>window.result.mounts>=2,{timeout:12000});assert.equal(new URL(page.url()).pathname,'/engineering');
 const authority=await page.evaluate(()=>window.result);assert.ok(authority.contextReads>=4);assert.ok(authority.unmounts>=1);assert.ok(!authority.navigations.includes('/workspaces'));assert.equal(await page.getByRole('button',{name:'重新核验并刷新'}).count(),0);assert.deepEqual(errors,[]);
 console.log('PASS production setup stays inline through save/check/generate/transient reads; exactly one dispatch, fresh catalog retry, exact new channel; auxiliary/central automatic publication skips preview reads with one shared save-and-apply action; shell scope change clears old views and automatically recovers on the same authorized page.');
 }finally{await browser?.close();if(server)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
