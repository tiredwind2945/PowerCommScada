#!/usr/bin/env node
// Full shell/controller/workflow HTTP path: scope epochs can change without an IAM version change.
const assert=require('node:assert/strict'),fs=require('node:fs'),os=require('node:os'),path=require('node:path'),http=require('node:http');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require('playwright');const root=path.resolve(__dirname,'../..');
(async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'publication-scope-'));let browser,server;
 try{
  const entry=path.join(dir,'entry.jsx');fs.writeFileSync(entry,`
import React from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import AppShell from ${JSON.stringify(path.join(root,'web/app/AppShell.jsx'))};
import {mountScadaController} from ${JSON.stringify(path.join(root,'web/hosts/scada/controller.js'))};
import {createScadaViews} from ${JSON.stringify(path.join(root,'web/hosts/scada/views.jsx'))};
import {createScadaRequester} from ${JSON.stringify(path.join(root,'web/shared/http/scada-http.mjs'))};
import html from ${JSON.stringify(path.join(root,'web/hosts/scada/workspace.html'))};
const mode=new URLSearchParams(location.search).get('case');
const r=window.result={writes:[],reads:[],navigations:[],mounts:0,unmounts:0,contextReads:0,scopeErrors:0,target:null};
const common={schemaVersion:'1',projectId:'fixture'},project={projectId:'fixture',name:'测试工程',status:'pending_activation',rowVersion:'1',activeRevisionId:null};
let generated=false,version='1',publicationId='',dispatched=false,invalidated=false,directoryFailure=false,contextFailures=2,burst=false;
const source=id=>({channelId:'channel-'+id,name:id,nodeId:'node-1',vendor:'',protocolId:'iec104',remoteAddress:'127.0.0.1',port:2404,commonAddress:1,stationTimeZone:'Asia/Shanghai',equipmentCode:'',equipmentName:'',category:'general',stationCode:'site',stationName:'',files:[{fileId:'file-'+id,name:id+'.csv',format:'csv',contentBase64:'bmFtZSx0eXBlLGFwcA==',sha256:'a'.repeat(64),sheetName:'',headerRow:1,mapping:{},defaults:{},ioaStart:1,autoRecognize:true}]});
const sources=['old','new'].map(source),response=(body,status=200)=>new Response(JSON.stringify(body),{status});
const task=()=>({...common,publicationId,revisionId:'draft',nodeId:'node-1',status:dispatched?'completed':'pending_authorization',rowVersion:'6',expectedActualRevision:null,sourceRowVersion:version,artifactRowVersion:'1',updatedAt:'2026-11-15T00:00:00Z'});
const scopeError=()=>{invalidated=true;r.scopeErrors++;return response({code:'SCOPE_CHANGED',message:'授权范围已变化，请重新读取'},403);};
window.fetch=async(url,options={})=>{
 const u=new URL(url,location.origin),p=u.pathname,post=options.method==='POST',body=post?JSON.parse(options.body):{};
 (post?r.writes:r.reads).push(p);
 if(p==='/api/v1/web/host')return response({schemaVersion:'1',webContractVersion:'1',hostKind:'scada',authKind:'sessionCookie'});
 if(p==='/api/v1/web/business')return response({schemaVersion:'1',state:'fixed',business:'forward',version:'1',writable:false,runtimeReady:true});
 if(p==='/api/v1/auth/me')return response({schemaVersion:'1',user:{userId:'user',username:'admin'},csrfToken:'csrf',authzVersion:'1'});
 if(p==='/api/v1/web/context'){
  r.contextReads++;if(invalidated&&contextFailures-->0){if(mode==='burst'&&!burst){burst=true;void createScadaRequester(window.fetch)('/fixture/inflight-read').catch(()=>{});}return response({message:'busy'},503);}
  return response({schemaVersion:'1',hostKind:'scada',configAuthority:'scadaProject',business:'forward',authzVersion:mode==='changed'&&invalidated?'2':'1',modules:['configuration','monitoring'],workspaces:[{id:'engineering',name:'工程配置',entryPath:'/engineering'},{id:'ops',name:'运行监控',entryPath:'/ops'}]});
 }
 if(p==='/fixture/inflight-read'){await new Promise(resolve=>setTimeout(resolve,50));return scopeError();}
 if(p==='/api/v1/projects'){
  if(mode==='directory'&&dispatched&&!directoryFailure){directoryFailure=true;return scopeError();}
  return response({...common,projects:[project],nextAfterProjectId:null});
 }
 if(p==='/api/v1/draft-revisions/list')return response({...common,activeRevisionId:project.activeRevisionId,projectRowVersion:project.rowVersion,drafts:project.activeRevisionId?[]:[{...common,revisionId:'draft',status:'draft',basedOnRevisionId:null,rowVersion:version,revisionNumber:'1',changeNote:'',updatedAtUtc:'2026-11-15T00:00:00Z'}],nextBeforeRevisionNumber:null});
 if(p==='/api/v1/draft-revisions')return response({...common,revisionId:'draft',status:'draft',basedOnRevisionId:null,rowVersion:version,revisionNumber:'1'});
 if(p==='/api/v1/engineering/setup'&&!post)return response({...common,revisionId:'draft',projectName:project.name,revisionRowVersion:version,setupRowVersion:version,nodeIds:['node-1'],generationInputCurrent:generated,generationCurrent:generated,channelCount:2,pointCount:20000,setup:{schemaVersion:1,projectId:'fixture',scheme:'forward',sources,drawings:[],resolutions:{}}});
 if(p==='/api/v1/engineering/setup'){version='2';return response({...common,revisionId:'draft',operationId:body.operationId,action:'save',revisionRowVersion:version,setupRowVersion:version});}
 if(p==='/api/v1/engineering/plan')return response({...common,revisionId:'draft',revisionRowVersion:version,setupRowVersion:version,ready:true,issueCount:0,issues:[],files:sources.map(s=>({fileId:s.files[0].fileId,channelId:s.channelId,sampleRows:[{row:2,plannedIoa:1,resultIoa:1,cells:['状态']}]})),candidates:[],channels:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64)});
 if(p==='/api/v1/engineering/generate'){generated=true;version='3';return response({...common,revisionId:'draft',operationId:body.operationId,action:'generate',revisionRowVersion:version,setupRowVersion:version});}
 if(p==='/api/v1/draft-channels/list')return response({...common,revisionId:'draft',revisionRowVersion:version,channels:sources.map(s=>({channelId:s.channelId,nodeId:s.nodeId,protocolId:'iec104',enabled:true})).reverse(),nextAfterChannelId:null});
 if(p==='/api/v1/draft-artifacts')return response({...common,revisionId:'draft',nodeId:'node-1',revisionRowVersion:version,artifactRowVersion:'1',artifactCurrent:true,artifactFormat:'legacy'});
 if(p==='/api/v1/publication-sources')return response({...common,revisionId:'draft',nodeId:'node-1',sourceRowVersion:version,artifactRowVersion:'1',activationRequired:true,expectedActualRevision:null,nodeOnline:true});
 if(p==='/api/v1/activation-tasks'){publicationId=body.publicationId;return response(task());}
 if(p==='/api/v1/publication-tasks/dispatch'){dispatched=true;project.activeRevisionId='draft';project.status='active';project.rowVersion='2';return response({...common,publicationId,accepted:true});}
 if(p==='/api/v1/publication-tasks'){
  if(dispatched&&mode!=='directory'&&!invalidated)return mode==='denied'?response({code:'PUBLICATION_ACCESS_DENIED',message:'查询权限已撤销'},403):scopeError();
  if(!dispatched)return response({code:'PUBLICATION_TASK_NOT_FOUND'},404);
  return response(task());
 }
 throw Error('Unexpected HTTP '+p);
};
function Workspace(props){
 const node=React.useRef(),api=React.useRef();
 React.useLayoutEffect(()=>{r.mounts++;node.current.innerHTML=html;const views=createScadaViews(node.current);views.updateDataBrowser=c=>{if(c.visible)r.target=c.publicationTarget;};api.current=mountScadaController({container:node.current,views,...props});return()=>{r.unmounts++;api.current.dispose();api.current=null;};},[]);
 React.useLayoutEffect(()=>{api.current?.update(props);},[props]);return <div ref={node}/>;
}
const registry={hostKind:'scada',authKind:'sessionCookie',webContractVersion:'1',workspacePaths:['/engineering','/ops'],documentRoutes:['/','/login','/workspaces','/engineering','/ops','/password'],modules:['configuration','monitoring'],Workspace};
for(const name of ['pushState','replaceState']){const original=history[name].bind(history);history[name]=(...args)=>{r.navigations.push(args[2]);return original(...args);};}
createRoot(document.getElementById('root')).render(<AppShell registry={registry} transport={(...args)=>window.fetch(...args)}/>);
  `);
  await build({entryPoints:[entry],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',external:['/assets/*'],define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},loader:{'.html':'text','.svg':'text','.png':'dataurl'},logLevel:'silent'});
  server=http.createServer((req,res)=>{const asset=req.url==='/app.js'?'app.js':req.url==='/app.css'?'app.css':null;res.setHeader('content-type',asset?(asset.endsWith('.js')?'application/javascript':'text/css'):'text/html');res.end(asset?fs.readFileSync(path.join(dir,asset)):'<link rel="stylesheet" href="/app.css"><main id="root"></main><script src="/app.js"></script>');});
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));browser=await chromium.launch({headless:true,executablePath:'/usr/bin/google-chrome'});
  for(const mode of ['task','changed','directory','burst','denied']){
   const page=await browser.newPage({viewport:{width:1366,height:900}}),errors=[];page.on('pageerror',e=>errors.push(e.message));
   await page.goto('http://127.0.0.1:'+server.address().port+'/engineering?case='+mode);await page.getByRole('button',{name:'检查与发布',exact:true}).click();
   if(mode==='denied'){
    await page.getByRole('button',{name:'继续核验本次发布',exact:true}).waitFor();const r=await page.evaluate(()=>window.result);assert.equal(r.scopeErrors,0);assert.equal(r.target,null);assert.equal(r.mounts,1);assert.equal(new URL(page.url()).pathname,'/engineering');
   }else{
    await page.waitForFunction(()=>window.result.target?.channelId==='channel-new',null,{timeout:20000}).catch(async e=>{console.error(mode,await page.evaluate(()=>({result:window.result,text:document.body.innerText})),errors);throw e;});const r=await page.evaluate(()=>window.result);
    assert.equal(r.scopeErrors,mode==='burst'?2:1);assert.ok(r.unmounts>=1);assert.ok(r.contextReads>=4);assert.equal(r.target.projectId,'fixture');assert.equal(r.target.revisionId,'draft');assert.equal(r.target.nodeId,'node-1');
    assert.equal(r.navigations.filter(x=>x==='/ops').length,1);assert.ok(!r.navigations.includes('/workspaces'));assert.equal(new URL(page.url()).pathname,'/ops');
   }
   const r=await page.evaluate(()=>window.result);for(const p of ['/api/v1/engineering/setup','/api/v1/engineering/generate','/api/v1/activation-tasks','/api/v1/publication-tasks/dispatch'])assert.equal(r.writes.filter(x=>x===p).length,1,mode+' must not repeat '+p);
   assert.deepEqual(errors,[]);console.log('PASS '+mode+': full HTTP workflow, scope recheck, original-task recovery, channel target and no duplicate writes');await page.close();
  }
 }finally{await browser?.close();if(server)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(e=>{console.error(e);process.exitCode=1;});
