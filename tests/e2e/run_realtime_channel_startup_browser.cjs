#!/usr/bin/env node
// Cold reload through the real shell and workspace; isolated, read-only HTTP fixtures.
const assert = require('node:assert/strict');
const fs = require('node:fs'), path = require('node:path'), http = require('node:http'), os = require('node:os');
const {build} = require(require.resolve('esbuild', {paths: [path.resolve(__dirname, '../../web')]}));
const {chromium} = require('playwright');
const root = path.resolve(__dirname, '../..');
(async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'realtime-channel-startup-'));
  let server, browser;
  try {
    fs.writeFileSync(path.join(dir, 'entry.jsx'), `
import React from ${JSON.stringify(path.join(root, 'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root, 'web/node_modules/react-dom/client.js'))};
import AppShell from ${JSON.stringify(path.join(root, 'web/app/AppShell.jsx'))};
import {RealtimeDataWorkspace} from ${JSON.stringify(path.join(root, 'web/features/data/RealtimeDataWorkspace.jsx'))};
function Workspace({context,visible,onSessionExpired}) {
  const [projectId,setProjectId]=React.useState(''),[epoch,setEpoch]=React.useState(0);
  window.fixture={setProjectId,setEpoch,changes:[]};
  return <><div id="forward-runtime-navigation"/><RealtimeDataWorkspace context={{...context,projectId,epoch:context.requestGeneration+':'+epoch,visible,actorUserId:'user',onSessionExpired,onProjectChanged:id=>{window.fixture.changes.push({id,at:performance.now()});setProjectId(id);}}}/></>;
}
const registry={hostKind:'scada',authKind:'sessionCookie',webContractVersion:'1',workspacePaths:['/ops'],documentRoutes:['/','/ops','/login','/workspaces','/password'],modules:['monitoring'],Workspace};
createRoot(document.getElementById('root')).render(<AppShell registry={registry}/>);
`);
    await build({entryPoints:[path.join(dir,'entry.jsx')],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',external:['/assets/*'],loader:{'.svg':'text','.png':'dataurl','.html':'text'},define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},logLevel:'silent'});
    server=http.createServer((req,res)=>{const asset=['/app.js','/app.css'].includes(req.url)?req.url.slice(1):null;res.setHeader('content-type',asset?(asset.endsWith('.js')?'application/javascript':'text/css'):'text/html');res.end(asset?fs.readFileSync(path.join(dir,asset)):'<link rel="stylesheet" href="/app.css"><div id="root"></div><script src="/app.js"></script>');});
    await new Promise((resolve,reject)=>server.once('error',reject).listen(0,'127.0.0.1',resolve));
    browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
    const page=await browser.newPage({viewport:{width:1366,height:900}}), requests=[], errors=[];
    let current='p', deny=false, holdChannel=false, releasePoints, releaseChannel;
    const pendingPoints=new Promise(resolve=>{releasePoints=resolve;});
    const pendingChannel=new Promise(resolve=>{releaseChannel=resolve;});
    page.on('pageerror',error=>errors.push(error.message));
    page.on('requestfailed',request=>{if(request.url().includes('/api/')) requests.push({failed:request.url(),reason:request.failure()?.errorText,at:Date.now()});});
    const channelKey=id=>Buffer.from(JSON.stringify(['node',id])).toString('base64url');
    await page.route('**/api/**',async route=>{
      const url=new URL(route.request().url()), p=url.pathname, fields=url.searchParams;
      requests.push({path:p,query:fields.toString(),at:Date.now()});
      assert.equal(route.request().method(),'GET');
      const json=body=>route.fulfill({json:body});
      if(p==='/api/v1/web/host') return json({schemaVersion:'1',webContractVersion:'1',hostKind:'scada',authKind:'sessionCookie'});
      if(p==='/api/v1/web/business') return json({schemaVersion:'1',state:'fixed',business:'forward',version:'1',writable:false,runtimeReady:true});
      if(p==='/api/v1/auth/me') return json({schemaVersion:'1',user:{userId:'user',username:'admin'},csrfToken:'csrf',authzVersion:'1'});
      if(p==='/api/v1/web/context') return json({schemaVersion:'1',hostKind:'scada',configAuthority:'scadaProject',business:'forward',authzVersion:'1',modules:['monitoring'],workspaces:[{id:'ops',name:'运行监控',entryPath:'/ops'}]});
      if(p==='/api/v1/projects') return json({schemaVersion:'1',projects:[{projectId:current,name:'工程 '+current,status:'active',activeRevisionId:'r-'+current}],nextAfterProjectId:null});
      if(p==='/api/v1/runtime/catalog/projects') return json({schemaVersion:1,purpose:'realtime',projects:[{projectId:current,name:'工程 '+current,status:'active',activeRevisionId:'r-'+current}],nextAfterProjectId:null});
      if(p==='/api/v1/runtime/catalog/channels') {
        if(deny) return route.fulfill({status:403,json:{code:'POINT_ACCESS_DENIED',message:'权限已撤销'}});
        const id=fields.get('projectId');
        if(holdChannel) await pendingChannel;
        return json({schemaVersion:1,purpose:'realtime',projectId:id,activeRevisionId:'r-'+id,channels:[{channelKey:channelKey(id),nodeId:'node',channelId:id,name:'通道 '+id,archived:false}],nextAfterChannelKey:null}).catch(()=>{});
      }
      if(p==='/api/v1/runtime/catalog/points') {await pendingPoints;const id=fields.get('projectId');return route.fulfill({json:{schemaVersion:1,purpose:'realtime',projectId:id,activeRevisionId:'r-'+id,indexFingerprint:'a'.repeat(64),points:[],nextAfterPointId:null}}).catch(()=>{});}
      if(p==='/api/v1/forwarding/runtime') return json({schemaVersion:1,projectId:fields.get('projectId'),revisionId:'r-'+fields.get('projectId'),nodes:[]});
      if(p==='/api/v1/forwarding/published') {const id=fields.get('projectId');return json({schemaVersion:1,projectId:id,revisionId:'r-'+id,revisionRowVersion:'1',configurationRowVersion:'1',contentSha256:'a'.repeat(64),configuration:{schemaVersion:2,projectId:id,destinations:[],mappings:[],iec104Ranges:[]}});}
      if(p==='/api/v1/engineering/published/page') {const id=fields.get('projectId');return json({schemaVersion:'1',projectId:id,projectName:'工程 '+id,revisionId:'r-'+id,revisionRowVersion:'1',nodeActualStatus:'not_verified',channels:[],points:[],directory:null,pointCount:0,nextAfterPointId:null,filter:{channelId:'',equipmentId:'',text:''}});}
      return route.fulfill({status:404,json:{message:'not in fixture'}});
    });
    try {
      const origin=`http://127.0.0.1:${server.address().port}/ops`;
      await page.goto(origin);
      await page.getByRole('button',{name:'通道 p，待核验',exact:true}).waitFor({timeout:6000});
      await page.waitForTimeout(400);
      assert.equal(requests.filter(r=>r.path==='/api/v1/projects').length,1,'sole current project must not be read again after propagating its ID');
      if(requests.filter(r=>r.path==='/api/v1/runtime/catalog/channels').length!==1) console.error('startup trace:',requests,await page.evaluate(()=>window.fixture.changes));
      assert.equal(requests.filter(r=>r.path==='/api/v1/runtime/catalog/channels').length,1,'same project must not abort and restart the channel read');
      await Promise.all([page.waitForRequest(req=>new URL(req.url()).pathname==='/api/v1/runtime/catalog/points'),page.getByRole('button',{name:'通道 p，待核验',exact:true}).click()]);
      assert.equal(await page.getByRole('button',{name:'通道 p，待核验',exact:true}).isVisible(),true,'channel tree renders while points are pending');
      const reloadAt=requests.length;
      await page.reload();
      await page.getByRole('button',{name:'通道 p，待核验',exact:true}).waitFor({timeout:6000});
      await page.waitForTimeout(400);
      const afterReload=requests.slice(reloadAt);
      assert.equal(afterReload.filter(r=>r.path==='/api/v1/projects').length,1,'reload resolves current project once');
      assert.equal(afterReload.filter(r=>r.path==='/api/v1/runtime/catalog/channels').length,1,'reload reads channel directory once');
      current='q';await page.evaluate(()=>window.fixture.setProjectId('q'));
      await page.getByRole('button',{name:'通道 q，待核验',exact:true}).waitFor({timeout:6000});
      assert.equal(await page.getByRole('button',{name:'通道 p，待核验',exact:true}).count(),0,'project switch removes old channel');
      holdChannel=true;
      await Promise.all([page.waitForRequest(req=>new URL(req.url()).pathname==='/api/v1/runtime/catalog/channels'),page.evaluate(()=>window.fixture.setEpoch(v=>v+1))]);
      deny=true;
      await Promise.all([page.waitForResponse(response=>new URL(response.url()).pathname==='/api/v1/runtime/catalog/channels'&&response.status()===403),page.evaluate(()=>window.fixture.setEpoch(v=>v+1))]);
      await page.waitForFunction(()=>!document.body.innerText.includes('通道 q'));
      releaseChannel();releasePoints();
      await page.waitForTimeout(300);
      assert.equal(await page.getByRole('button',{name:/通道 [pq]，待核验/}).count(),0,'late prior channel/point responses cannot restore channels after revocation');
      assert.deepEqual(errors,[]);
      console.log('PASS: real shell cold reload, single project/channel reads, slow points, project switch and revocation');
    } finally {releaseChannel();releasePoints();await page.close();}
  } finally {await browser?.close();if(server?.listening)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
