#!/usr/bin/env node
// Exercise the production host/controller with a published project and isolated APIs.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const http = require('node:http');
const {chromium} = require('playwright');
const directory = path.resolve(process.argv[2] || path.join(__dirname, '../../web/dist'), 'scada');
const manifest = JSON.parse(fs.readFileSync(path.join(directory, 'web-build.json')));
const assets = new Map(manifest.assets.map(asset => [asset.url, asset]));
const server = http.createServer((req, res) => {
  const pathname = new URL(req.url, 'http://localhost').pathname;
  const filename = manifest.documentRoutes.includes(pathname) ? '/index.html' : pathname;
  const asset = assets.get(filename);
  if (!asset) return res.writeHead(404).end();
  res.writeHead(200, {'content-type': asset.mimeType}).end(fs.readFileSync(path.join(directory, filename)));
});
(async () => {
  await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
  const browser = await chromium.launch({headless:true, executablePath:process.env.CHROME_PATH || '/usr/bin/google-chrome'});
  const page=await browser.newPage({viewport:{width:1920,height:1080}});
  const errors=[],writes=[],output=process.env.GRAPH_SCREENSHOTS;
  const shot=async key=>{if(output)await page.screenshot({path:path.join(output,'graph-'+key+'.png'),animations:'disabled'});};
  const button=name=>page.getByRole('button',{name,exact:true}),click=name=>button(name).click();
  const label=name=>page.getByLabel(name,{exact:true});
  const dialog=page.getByRole('dialog',{name:'图模版本管理'});
  const projectId='project',published='published',nodeId='node-1';
  const header={schemaVersion:1,projectId,activeRevisionId:published,projectRowVersion:'5'};
  const project={projectId,name:'东岭站',status:'active',activeRevisionId:published,rowVersion:'5'};
  const versions=new Map();
  const updatedAtUtc='2026-12-23T10:00:00.000Z';
  let task,restored,dispatches=0,staleImpact=false,drop=true;
  const {createScene}=await import('../../web/features/screens/model.mjs');
  const {planPrimaryUpdate}=await import('../../web/features/screens/primary-update.mjs');
  const model=structuredClone(require('../../contracts/equipment/v1/primary-wiring.example.json'));
  model.projectId=projectId;
  model.stations[0].name='东岭变电站';
  for(const item of model.equipment) item.configurationStatus='ready';
  const wiring=model.primaryWiring;
  wiring.nodes[1].name='10 kV Ⅰ段母线';
  wiring.nodes.push({...wiring.nodes[1],nodeId:'second',name:'10 kV Ⅱ段母线'});
  const make=(id,n,changeNote,second)=>{
    const directory=structuredClone(model);
    if(second)directory.primaryWiring.devices[1].terminals[0].nodeId='second';
    const base=versions.get('first')?.screens[0].scene;
    const scene=planPrimaryUpdate(base?structuredClone(base):{...createScene(projectId,'main','东岭站一次接线图'),width:670,height:700},directory,'station-1').scene;
    versions.set(id,{version:{revisionId:id,revisionNumber:String(n),revisionRowVersion:'1',status:n>2?'draft':'published',
      changeNote,basedOnRevisionId:n===1?null:n===2?'first':published,updatedAtUtc},directory,directoryRowVersion:'1',
      screens:[{screenId:'main',rowVersion:'1',scene}]});
  };
  make('first',1,'初始接线 · 101 接入Ⅰ段母线',false);
  make(published,2,'101 断路器改接Ⅱ段母线',true);
  make('draft',3,'待校验的配电图',false);
  versions.get('draft').directory=versions.get(published).directory;
  page.setDefaultTimeout(7500);
  page.on('pageerror',e=>errors.push(e.message));
  try {
    await page.route('**/api/**',async route=>{
      const req=route.request(),url=new URL(req.url()),pathname=url.pathname;
      const p=url.pathname.slice(7),id=url.searchParams.get('revisionId');
      const method=req.method(),input=method==='POST'?req.postDataJSON():null;
      if(method!=='GET')writes.push(p);
      const send=(body,status=200)=>route.fulfill({json:body,status});
      const ok=values=>send({schemaVersion:'1',projectId,...values});
      if(p==='/screens/versions'){
        if(!input){
          if(url.searchParams.get('checkPublication')==='true'){
            assert.equal(versions.get(id).version.status,'draft');
            const ready=id===restored;
            return send({...header,...versions.get(id),publicationCheck:{ready,message:ready?'':'设备目录与画面引用不一致。'}});
          }
          return send({...header,...(id?versions.get(id):{versions:[...versions.values()].reverse().map(v=>v.version),nextBeforeRevisionNumber:null})});
        }
        assert.equal(input.sourceRevisionId,'first');
        assert.equal(input.expectedActiveRevisionId,published);
        assert.equal(input.expectedProjectRowVersion,'5');
        assert.equal(req.headers()['x-csrf-token'],'fixture');
        restored=input.revisionId;
        assert(!versions.has(restored));
        const copy=structuredClone(versions.get(input.sourceRevisionId));
        copy.version={...copy.version,revisionId:restored,revisionNumber:'4',status:'draft',basedOnRevisionId:published,changeNote:input.changeNote};
        versions.set(restored,copy);
        header.projectRowVersion=project.rowVersion='6';
        if(drop){drop=false;return route.abort('failed');}
        return send({schemaVersion:1,projectId,version:versions.get(restored).version},201);
      }
      if(p==='/engineering/setup')return ok({revisionId:id,revisionRowVersion:'1',setupRowVersion:'1',nodeIds:[nodeId],
        setup:{schemaVersion:1,projectId,scheme:'central',sources:[],drawings:[],resolutions:{},
          stationInfo:{name:'东岭站',voltageLevel:'110',city:'上海'}}});
      if(p==='/projects')return send({schemaVersion:'1',projects:[project],nextAfterProjectId:null});
      if(p==='/draft-revisions/list')return ok({drafts:[],activeRevisionId:published,projectRowVersion:project.rowVersion,nextBeforeRevisionNumber:null});
      if(p==='/draft-revisions' && id)return ok({...versions.get(id).version,rowVersion:'1'});
      if(p==='/screens/published')return send({schemaVersion:1,projectId,revisionId:published,screens:[]});
      if(p==='/screens/draft') {
        const rows=versions.get(id).screens;
        return send({schemaVersion:1,projectId,revisionId:id,revisionRowVersion:'1',
          ...(url.searchParams.get('screenId')?rows[0]:{screens:rows.map(r=>({screenId:r.screenId,name:r.scene.name,rowVersion:r.rowVersion}))})});
      }
      if(p==='/engineering/publication-impact')return send({...header,revisionId:id,revisionRowVersion:staleImpact?'2':'1',
        groups:[{section:'other',label:'图模',added:0,removed:0,changed:2,sensitive:0,examples:[]}]});
      if(p==='/draft-channels/list')return ok({revisionId:id,revisionRowVersion:'1',nextAfterChannelId:null,
        channels:[{channelId:'input',nodeId,enabled:true,protocolId:'iec104'}]});
      if(p==='/draft-artifacts')return ok({revisionId:id,nodeId,revisionRowVersion:'1',artifactRowVersion:'1',artifactCurrent:true});
      if(p==='/publication-sources')return ok({revisionId:id,nodeId,sourceRowVersion:'1',artifactRowVersion:'1',
        activationRequired:false,expectedActualRevision:published,nodeOnline:true});
      if(p==='/publication-tasks'){
        if(input){
          assert.equal(input.revisionId,restored);
          assert.equal(input.expectedActualRevision,published);
          task={...input,status:'pending_authorization',updatedAt:updatedAtUtc,rowVersion:'1'};
        }
        if(task)return ok(task);
        return send({code:'PUBLICATION_TASK_NOT_FOUND',message:'无任务'},404);
      }
      if(p==='/publication-tasks/dispatch'){
        assert.equal(input.publicationId,task.publicationId);
        assert.equal(task.revisionId,restored);
        dispatches++;
        task.status='completed';task.rowVersion='2';
        project.activeRevisionId=restored;project.rowVersion='7';
        return ok({accepted:true,publicationId:input.publicationId});
      }
      let status=200,body;
      if (pathname === '/api/v1/web/host') body={schemaVersion:'1',webContractVersion:'1',hostKind:'scada',authKind:'sessionCookie'};
      else if (pathname === '/api/v1/web/business') body={schemaVersion:'1',state:'fixed',business:'central',writable:false};
      else if (pathname === '/api/v1/auth/me') body={schemaVersion:'1',user:{userId:'fixture',username:'fixture',displayName:'测试'},csrfToken:'fixture',authzVersion:'1'};
      else if (pathname === '/api/v1/web/context') body={schemaVersion:'1',hostKind:'scada',configAuthority:'scadaProject',authzVersion:'1',
        modules:manifest.modules,workspaces:['ops','engineering','diagnostics'].map(id=>({id,name:id,entryPath:'/'+id}))};
      else if(p==='/runtime/catalog/projects')body={schemaVersion:1,purpose:url.searchParams.get('purpose'),projects:[project],nextAfterProjectId:null};
      else if(p==='/runtime/catalog/channels')body={schemaVersion:1,purpose:'realtime',projectId,activeRevisionId:published,channels:[],nextAfterChannelKey:null};
      else if(p==='/runtime/catalog/points')body={schemaVersion:1,purpose:'realtime',projectId,activeRevisionId:published,points:[],indexFingerprint:'a'.repeat(64),nextAfterPointId:null};
      else if(p.startsWith('/forwarding/'))return send({message:'未配置转发'},404);
      else {console.log('unhandled',p);status=404;body={message:'此接口不在隔离测试范围'};}
      return send(body,status);
    });
    const origin='http://127.0.0.1:'+server.address().port;
    const tab=async name=>{await click(name);await dialog.locator('.sc-graph-summary').waitFor();};
    await page.goto(origin+'/engineering');
    await page.locator('#engineering-nav-screens').click();
    await tab('图模版本');
    await shot('history');
    await dialog.locator('.sc-version-row').filter({hasText:'待校验的配电图'}).getByText('打开草稿').click();
    await label('选择画面').waitFor();
    await tab('图模版本');
    await tab('发布前校验');
    await dialog.getByText(/存在阻止发布的错误/).waitFor();
    await dialog.getByText(/设备目录与画面引用不一致。/).waitFor();
    assert(await button('联合发布图模').isDisabled());
    await shot('errors');
    await tab('历史比对');
    await label('比对基准').selectOption('first');
    await label('目标版本').selectOption(published);
    await dialog.getByText(/接入节点.*Ⅰ段母线.*Ⅱ段母线/).first().click();
    await shot('compare');
    await tab('联合回滚');
    await label('确认创建回滚草稿').check();
    await shot('restore');
    await click('创建回滚草稿');
    await dialog.getByText(/回滚草稿结果待核验/).waitFor();
    assert.equal(project.activeRevisionId,published);
    assert.equal(task,undefined);
    await page.reload();
    await page.locator('#engineering-nav-screens').click();
    await click('核查回滚草稿');
    await dialog.getByText(/回滚草稿结果待核验/).waitFor();
    await dialog.getByRole('button',{name:'核查回滚草稿',exact:true}).click();
    await dialog.waitFor({state:'hidden'});
    await label('选择画面').waitFor();
    await tab('图模版本');
    await dialog.getByText(/修订 4 · 草稿/).first().waitFor();
    await tab('发布前校验');
    await label('确认图模联合发布').check();
    await shot('ready');
    staleImpact=true;
    await click('联合发布图模');
    await page.getByText(/重新执行图模发布校验/).first().waitFor();
    assert.equal(task,undefined);
    await page.locator('#engineering-error-message').locator('..').locator('..').getByRole('button',{name:'确定'}).click();
    staleImpact=false;
    await tab('图模版本');
    await tab('发布前校验');
    await label('确认图模联合发布').check();
    await click('联合发布图模');
    await button('确认并生效').waitFor();
    assert.equal(dispatches,0);
    const completed=page.waitForResponse(r=>dispatches===1 && r.request().method()==='GET' &&
      new URL(r.url()).pathname==='/api/v1/publication-tasks' && new URL(r.url()).searchParams.get('publicationId')===task.publicationId);
    await click('确认并生效');
    assert.equal((await (await completed).json()).status,'completed');
    assert.equal(dispatches,1);
    assert.deepEqual(writes,['/screens/versions','/publication-tasks','/publication-tasks/dispatch']);
    assert.deepEqual(errors,[]);
    console.log('Production host: versions, diff, blocked preflight, staged rollback, original ID recovery, stale review and explicit publication passed.');
  } catch(e) {
    console.error(e.message,errors,writes,(await page.locator('body').innerText()).slice(-950));
    await shot('failure');throw e;
  } finally {await browser.close();server.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
