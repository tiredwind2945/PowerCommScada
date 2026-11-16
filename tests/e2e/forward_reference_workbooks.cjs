'use strict';
// Opt-in: read the user's workbooks locally and use only a disposable MySQL
// instance and loopback product processes. No device or real project is used.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const net = require('node:net');
const tls = require('node:tls');
const {spawn, execFileSync} = require('node:child_process');
const {randomBytes, createHash} = require('node:crypto');
const {chromium} = require('playwright');

async function main() {
  const directory = process.env.POWERCOMMSCADA_REFERENCE_WORKBOOKS;
  const database = process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE;
  assert.ok(directory && fs.statSync(directory).isDirectory());
  assert.match(database || '', /^powercommscada_loop_[A-Za-z0-9_]+$/);
  assert.equal(process.env.POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION, '1');
  const names = fs.readdirSync(directory).filter(name => name.toLowerCase().endsWith('.xlsx')).sort();
  assert.equal(names.length, 79, 'expected the complete supplied workbook collection');
  const originals = names.map(name => {
    const bytes = fs.readFileSync(path.join(directory, name));
    return {name, bytes, sha256:createHash('sha256').update(bytes).digest('hex')};
  });
  const evidence = {scope:'reference-workbooks-quick-generation', workbooks:originals.length,
    sourceBytes:originals.reduce((sum, item) => sum + item.bytes.length, 0), complete:false};
  const evidencePath = process.env.POWERCOMMSCADA_REFERENCE_EVIDENCE;
  const save = () => { if (evidencePath) {fs.mkdirSync(path.dirname(evidencePath),{recursive:true});fs.writeFileSync(evidencePath,JSON.stringify(evidence,null,2)+'\n',{mode:0o600});} };
  const password = randomBytes(24).toString('base64url');
  let fixture, info, browser; const sockets = new Set();
  const proxy = tls.createServer(socket => {
    if (!info) return socket.destroy();
    const upstream = net.connect(info.httpPort, '127.0.0.1');
    for (const stream of [socket,upstream]) {sockets.add(stream);stream.on('error',()=>{socket.destroy();upstream.destroy();});stream.on('close',()=>sockets.delete(stream));}
    socket.pipe(upstream).pipe(socket);
  });
  proxy.on('tlsClientError',()=>{});
  await new Promise(resolve=>proxy.listen(0,'127.0.0.1',resolve));
  const origin=`https://127.0.0.1:${proxy.address().port}`;
  const control=async action=>fetch(`http://127.0.0.1:${info.controlPort}/control`,{method:'POST',headers:{'X-Test-Token':info.controlToken,'Content-Type':'application/json'},body:JSON.stringify({action}),signal:AbortSignal.timeout(15000)});
  try {
    fixture=spawn(process.argv[2],[],{env:{...process.env,POWERCOMMSCADA_LOOP_ORIGIN:origin,POWERCOMMSCADA_FORWARD_80:'1',
      POWERCOMMSCADA_LOOP_BOOTSTRAP_PASSWORD:password,POWERCOMMSCADA_LOOP_LIFETIME_MS:'1800000'},stdio:['ignore','pipe','pipe']});
    let stderr='';fixture.stderr.on('data',data=>{stderr=(stderr+data).slice(-3000);});
    info=await new Promise((resolve,reject)=>{let out='';const timer=setTimeout(()=>reject(Error('fixture startup timeout')),180000);
      fixture.once('exit',code=>{clearTimeout(timer);reject(Error(`fixture exited ${code}: ${stderr}`));});
      fixture.stdout.on('data',data=>{out+=data;const end=out.indexOf('\n');if(end>=0){clearTimeout(timer);try{resolve(JSON.parse(out.slice(0,end)));}catch(error){reject(error);}}});});
    let ready=false;for(let i=0;i<100&&!ready;i++){try{ready=(await fetch(`http://127.0.0.1:${info.httpPort}/api/v1/health`,{signal:AbortSignal.timeout(1000)})).status===200;}catch{}if(!ready)await new Promise(resolve=>setTimeout(resolve,200));}assert.ok(ready);
    proxy.setSecureContext({key:fs.readFileSync(info.key),cert:fs.readFileSync(info.certificate)});
    browser=await chromium.launch({headless:true,executablePath:process.env.POWERCOMMSCADA_TEST_BROWSER||'/usr/bin/google-chrome'});
    const context=await browser.newContext({ignoreHTTPSErrors:true}),page=await context.newPage();
    await page.goto(`${origin}/login`);const business=page.getByRole('radio',{name:'采集转发'});
    if(await business.isVisible())await business.check();await page.locator('#password').fill(password);
    const logging=page.waitForResponse(r=>new URL(r.url()).pathname==='/api/v1/auth/login'&&r.request().method()==='POST');
    await page.locator('#login-button').click();const login=await logging;assert.equal(login.status(),200);
    const auth=await login.json();await page.close();
    const headers={'Origin':origin,'X-CSRF-Token':auth.csrfToken,'Content-Type':'application/json'};
    async function api(route,data,method='POST') {
      const start=Date.now();const response=await context.request.fetch(origin+route,{method,headers,timeout:240000,...(data?{data}:{})});
      const body=await response.json();evidence.lastRequest={route:route.split('?')[0],status:response.status(),elapsedMs:Date.now()-start};save();
      if(!response.ok())throw Error(`${method} ${route.split('?')[0]}: HTTP ${response.status()} code ${body.code||'unknown'}`);
      return body;
    }
    const projectId='default-project',revisionId='reference-workbooks-draft',query=new URLSearchParams({projectId,revisionId});
    await api('/api/v1/engineering/initialize?projectId='+projectId,{schemaVersion:'1',projectId,revisionId,
      operationId:'reference-initialize',expectedProjectRowVersion:'1',name:'隔离点表容量验证',scheme:'forward'});
    let state=await api('/api/v1/engineering/setup?'+query,null,'GET');
    const sources=originals.map((item,index)=>({channelId:`channel-${index}`,name:`模拟通道 ${index+1}`,
      vendor:'',protocolId:'iec104',nodeId:'loop-node',remoteAddress:`192.0.2.${index+1}`,port:2404,commonAddress:1,
      stationTimeZone:'UTC',equipmentCode:'',equipmentName:'',category:'general',stationCode:'site',stationName:'测试站',
      files:[{fileId:`file-${index}`,name:item.name,format:'xlsx',contentBase64:item.bytes.toString('base64'),sha256:item.sha256,
        sheetName:'',headerRow:1,mapping:{},defaults:{},ioaStart:1,autoRecognize:true}]}));
    let start=Date.now();
    await api('/api/v1/engineering/setup?projectId='+projectId,{schemaVersion:'1',projectId,revisionId,operationId:'reference-save',
      expectedSetupRowVersion:state.setupRowVersion,expectedRevisionRowVersion:state.revisionRowVersion,
      setup:{schemaVersion:1,projectId,scheme:'forward',sources,drawings:[],resolutions:{}}});
    evidence.saveMs=Date.now()-start;state=await api('/api/v1/engineering/setup?'+query,null,'GET');
    assert.equal(state.setup.sources.length,79);assert.deepEqual(state.setup.sources.map(s=>s.files[0].sha256),originals.map(x=>x.sha256));
    const fields={revisionId,expectedRevisionRowVersion:state.revisionRowVersion,expectedSetupRowVersion:state.setupRowVersion};
    start=Date.now();const plan=await api('/api/v1/engineering/plan?projectId='+projectId,{schemaVersion:'1',projectId,...fields,detail:'automatic'});
    evidence.planMs=Date.now()-start;evidence.planReady=plan.ready;evidence.issueCount=plan.issueCount;
    evidence.issueCodes=[...new Set((plan.issues||[]).map(issue=>issue.code))];evidence.pointCount=plan.pointCount;save();
    assert.equal(plan.ready,true,`plan rejected: ${evidence.issueCodes.join(',')}`);assert.equal(plan.pointCount,168744);
    start=Date.now();const generated=await api('/api/v1/engineering/generate?projectId='+projectId,{schemaVersion:'1',projectId,...fields,
      operationId:'reference-generate',planSha256:plan.planSha256,planToken:plan.planToken,planCreatedAtUtc:plan.planCreatedAtUtc});
    evidence.generateMs=Date.now()-start;assert.equal(generated.action,'generate');assert.equal(generated.operationId,'reference-generate');
    state=await api('/api/v1/engineering/setup?'+query,null,'GET');assert.equal(state.pointCount,168744);assert.equal(state.channelCount,79);
    const sql="SELECT point_type,COUNT(*) FROM logical_points WHERE revision_id='reference-workbooks-draft' GROUP BY point_type ORDER BY point_type";
    const raw=execFileSync('mysql',['--no-defaults',`--socket=${process.env.POWERCOMMSCADA_TEST_ADMIN_MYSQL_SOCKET}`,'-uroot','--batch','--skip-column-names',database,'-e',sql],{encoding:'utf8',timeout:30000});
    const counts=Object.fromEntries(raw.trim().split('\n').map(line=>{const [kind,count]=line.split('\t');return [kind,Number(count)];}));
    assert.deepEqual(counts,{analog:70310,single_point:98434});evidence.persistedCounts=counts;
    const receiptSql="SELECT COUNT(*) FROM project_engineering_operations WHERE project_id='default-project' AND revision_id='reference-workbooks-draft' AND operation_id='reference-generate' AND action='generate'";
    const receipts=Number(execFileSync('mysql',['--no-defaults',`--socket=${process.env.POWERCOMMSCADA_TEST_ADMIN_MYSQL_SOCKET}`,'-uroot','--batch','--skip-column-names',database,'-e',receiptSql],{encoding:'utf8',timeout:30000}).trim());
    assert.equal(receipts,1);evidence.generationReceipts=receipts;
    for(const item of originals)assert.equal(createHash('sha256').update(fs.readFileSync(path.join(directory,item.name))).digest('hex'),item.sha256);
    if(evidencePath&&info.scadaLog){const destination=evidencePath+'.scada.log';fs.copyFileSync(info.scadaLog,destination);fs.chmodSync(destination,0o600);evidence.scadaLog=destination;}
    evidence.sourceFilesUnchanged=true;evidence.complete=true;save();console.log(JSON.stringify(evidence));
  } catch(error) {
    evidence.failure=String(error.message).slice(0,1000);
    // An unsuccessful write response can conceal a commit. Inspect the
    // disposable database read-only before shutting down the fixture; never
    // resubmit a generation with an uncertain outcome.
    try {
      const sql="SELECT 'point_count',COUNT(*) FROM logical_points WHERE revision_id='reference-workbooks-draft' UNION ALL SELECT 'channel_count',COUNT(*) FROM project_channels WHERE revision_id='reference-workbooks-draft' UNION ALL SELECT 'generation_receipts',COUNT(*) FROM project_engineering_operations WHERE project_id='default-project' AND operation_id='reference-generate' UNION ALL SELECT 'save_receipts',COUNT(*) FROM project_engineering_operations WHERE project_id='default-project' AND operation_id='reference-save' UNION ALL SELECT 'revision_row_version',COALESCE(MAX(row_version),0) FROM project_revisions WHERE revision_id='reference-workbooks-draft'";
      const raw=execFileSync('mysql',['--no-defaults',`--socket=${process.env.POWERCOMMSCADA_TEST_ADMIN_MYSQL_SOCKET}`,'-uroot','--batch','--skip-column-names',database,'-e',sql],{encoding:'utf8',timeout:30000});
      evidence.readOnlyFailureSnapshot=Object.fromEntries(raw.trim().split('\n').map(line=>{const [name,count]=line.split('\t');return [name,Number(count)];}));
    } catch(snapshotError) {evidence.readOnlyFailureSnapshotError=String(snapshotError.message).slice(0,200);}
    if(evidencePath && info)for(const [key,source] of [['scada',info.scadaLog],['forward',info.forwardLog],['mysql',process.env.POWERCOMMSCADA_REFERENCE_MYSQL_LOG]])try {
      if(source){const destination=evidencePath+'.'+key+'.log';fs.copyFileSync(source,destination);fs.chmodSync(destination,0o600);evidence[key+'Log']=destination;}
    } catch {}
    save();throw error;
  }
  finally {
    await browser?.close().catch(()=>{});if(info)await control('quit').catch(()=>{});
    if(fixture&&fixture.exitCode===null)await new Promise(resolve=>{const timer=setTimeout(()=>{fixture.kill('SIGTERM');resolve();},5000);fixture.once('exit',()=>{clearTimeout(timer);resolve();});});
    for(const socket of sockets)socket.destroy();await new Promise(resolve=>proxy.close(resolve));
  }
}
main().catch(error=>{console.error(error.message);process.exitCode=1;});
