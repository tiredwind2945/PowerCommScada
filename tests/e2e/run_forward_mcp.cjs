'use strict';

const assert = require('node:assert/strict');
const {spawn, execFileSync} = require('node:child_process');
const {once} = require('node:events');
const fs = require('node:fs');
const net = require('node:net');
const os = require('node:os');
const path = require('node:path');
const {createInterface} = require('node:readline');
const {setTimeout: delay} = require('node:timers/promises');
const {chromium} = require('playwright');

const repo = path.resolve(__dirname, '../..');
const build = path.resolve(process.argv[2] || path.join(repo,'.build/linux'));
const fixture = process.argv[3] ? path.resolve(process.argv[3]) : '';
const native = path.join(build,'server/app/powercommscada-server');
const helper = path.join(repo,'tools/ops/powercommscada-mcp');

async function freePort() {
  const reservation = net.createServer().listen(0,'127.0.0.1');
  await once(reservation,'listening');
  const {port} = reservation.address();
  await new Promise(resolve=>reservation.close(resolve));
  return port;
}

async function until(read,accept,description,ms=45000) {
  const end=Date.now()+ms;
  while (Date.now()<end) {
    const value=await read();
    if (accept(value)) return value;
    await delay(100);
  }
  throw Error(`Timed out: ${description}`);
}

class McpClient {
  constructor(command,args) {
    this.process=spawn(command,args,{stdio:['pipe','pipe','inherit']});
    this.pending=new Map();
    this.sequence=0;
    createInterface({input:this.process.stdout}).on('line',line=>{
      const result=JSON.parse(line);
      this.pending.get(result.id)?.(result);
    });
  }

  async rpc(method,params={}) {
    const id=++this.sequence;
    const response=await new Promise((resolve,reject)=>{
      const timer=setTimeout(()=>{this.pending.delete(id);reject(Error(`${method} RPC timeout`));},25000);
      this.pending.set(id,value=>{clearTimeout(timer);this.pending.delete(id);resolve(value);});
      this.process.stdin.write(JSON.stringify({jsonrpc:'2.0',method,params,id})+'\n');
    });
    assert.ok(!response.error,JSON.stringify(response));
    return response.result;
  }

  async call(name,params={}) {
    return (await this.rpc('tools/call',{name:`forward_${name}`,arguments:params})).structuredContent;
  }
}

async function main() {
  const instance=fs.mkdtempSync(path.join(os.tmpdir(),'pc-mcp-'));
  const data=path.join(instance,'data/scada');
  const upload=path.join(instance,'point-tables');
  const single=path.join(instance,'single-table');
  for (const dir of [data,upload,single,path.join(instance,'install')]) fs.mkdirSync(dir,{mode:0o700,recursive:true});
  const port=await freePort(), devicePort=await freePort();
  const origin=`http://127.0.0.1:${port}`;
  const args=['--instance','--business','forward','--data-dir',data,'--port',String(port),'--origin',origin];
  const env={...process.env,POWERCOMMSCADA_INSECURE_LAN_HTTP:'1'};
  execFileSync(native,[...args,'--initialize-instance','--initialize-only'],{env});
  const instanceId=execFileSync('python3',['-c',
    'import sqlite3,sys; print(sqlite3.connect(sys.argv[1]).execute("SELECT instance_id FROM instance").fetchone()[0])',
    path.join(data,'instance.sqlite')],{encoding:'utf-8'}).trim();
  fs.writeFileSync(path.join(instance,'installation.json'),JSON.stringify({instanceId}));
  fs.writeFileSync(path.join(instance,'install/deployment.json'),JSON.stringify({schemaVersion:5,scenario:'forward'}));
  const helperArgs=['--instance',instance];
  const mcp=new McpClient(helper,helperArgs);
  let children=[], server, browser, cookie='', csrf='';
  const start=(exe,args)=>{
    const child=spawn(exe,args,{env,stdio:['ignore','ignore','inherit']});
    children.push(child);
    return child;
  };
  const waitForService=()=>until(async()=>{
    try {return (await fetch(origin+'/api/v1/health')).ok && fs.existsSync(path.join(data,'codex-mcp.sock'));}
    catch {return false;}
  },Boolean,'forward instance');
  async function http(endpoint,{data,session=true,protectedWrite=true,prefix='/api/forward-local/v1/',expected=200}={}) {
    const headers={Origin:origin};
    if (session && cookie) headers.Cookie=cookie;
    if (data!==undefined) {
      headers['Content-Type']='application/json';
      if (session && protectedWrite && csrf) headers['X-CSRF-Token']=csrf;
    }
    const response=await fetch(origin+prefix+endpoint,{method:data===undefined?'GET':'POST',headers,
      body:data===undefined?undefined:JSON.stringify(data)});
    const body=await response.json();
    assert.equal(response.status,expected,JSON.stringify({endpoint,code:body.code,detail:body.detail}));
    return {response,body};
  }
  async function login() {
    const {response,body}=await http('auth/login',{prefix:'/api/v1/',session:false,
      data:{schemaVersion:'1',username:'admin',password:'admin123'}});
    cookie=response.headers.get('set-cookie').split(';',1)[0];
    csrf=body.csrfToken;
    assert.ok(csrf);
  }
  const grant=enabled=>http('mcp/grant',{data:{schemaVersion:1,enabled}});
  const stage=(folder,batchId)=>
    JSON.parse(execFileSync(helper,[...helperArgs,'stage',...(batchId?['--batch',batchId]:[]),'--',folder],
      {encoding:'utf8',timeout:60000}));
  async function prepare(args,desired='ready') {
    const job=await mcp.call('prepare_draft',args);
    assert.equal(job.ok,true,JSON.stringify(job));
    const result=await until(async()=>{
      const next=await mcp.call('get_job',{jobId:job.jobId,view:'issues',limit:5});
      return next;
    },value=>value.ok && value.state!=='preparing','MCP plan');
    assert.equal(result.state,desired,JSON.stringify(result));
    return result;
  }
  const rule=(mode,count,targetId,extra={})=>({mode,count,targetId,pointTypes:['single_point'],...extra});
  try {
    if (fixture) start(fixture,[String(devicePort)]);
    server=start(native,args);
    await waitForService();
    assert.equal((await mcp.rpc('initialize',{protocolVersion:'2025-11-25',capabilities:{},clientInfo:{name:'test',version:'1'}})).protocolVersion,'2025-11-25');
    const {tools}=await mcp.rpc('tools/list');
    if (process.env.POWERCOMMSCADA_TEST_CODEX) {
      const codex=new McpClient(process.env.POWERCOMMSCADA_TEST_CODEX,[
        'app-server','-c',`mcp_servers.forward_under_test.command=${JSON.stringify(helper)}`,
        '-c',`mcp_servers.forward_under_test.args=${JSON.stringify(helperArgs)}`,
      ]);
      try {
        await codex.rpc('initialize',{clientInfo:{name:'forward-test',version:'1'}});
        codex.process.stdin.write(JSON.stringify({method:'initialized'})+'\n');
        const status=await codex.rpc('mcpServerStatus/list',{serverName:'forward_under_test',detail:'toolsAndAuthOnly'});
        assert.deepEqual(Object.keys(status.data[0].tools).sort(),tools.map(tool=>tool.name).sort());
        console.log('PASS local Codex app-server discovers the five MCP tools');
      } finally {codex.process.stdin.end();}
    }
    assert.equal(tools.length,5);
    assert.ok(tools.every(tool=>!tool.name.includes('publish')));
    await http('mcp/grant',{session:false,expected:401});
    assert.equal((await mcp.call('list_context')).code,'MCP_DISABLED');
    await login();
    await http('mcp/grant',{data:{schemaVersion:1,enabled:true},protectedWrite:false,expected:403});
    assert.equal((await http('mcp/grant')).body.grant.enabled,false);

    const targets=[
      {id:'iec',name:'调度主站',protocol:'iec104Server',commonAddress:1},
      {id:'modbus',name:'Modbus',protocol:'modbusTcpServer',defaultUnitId:3,qualityLossPolicy:'allowWithDiagnostic'},
      {id:'udp',name:'UDP',protocol:'udpSender'},
      {id:'ev',name:'EV8000',protocol:'udpSender',payloadProfileId:'ev8000.point.v1',stationId:1,
        timestampZone:'Asia/Shanghai',missingSourceTime:'sendTime',qualityLossPolicy:'allowWithDiagnostic'},
      {id:'disabled',name:'停用目标',protocol:'udpSender',enabled:false},
    ];
    for (const target of targets) Object.assign(target,{address:'127.0.0.1',port:await freePort()});
    browser=await chromium.launch({headless:true,executablePath:process.env.POWERCOMMSCADA_TEST_BROWSER || '/usr/bin/google-chrome',
      args:['--no-sandbox','--disable-dev-shm-usage']});
    const page=await browser.newPage({viewport:{width:1440,height:1000}});
    page.setDefaultTimeout(20000);
    await page.goto(origin+'/engineering');
    await page.locator('#password').fill('admin123');
    await page.locator('#login-button').click();
    const advanced=page.getByRole('button',{name:'高级配置',exact:true});
    await advanced.waitFor();
    await advanced.click();
    await page.getByRole('button',{name:'启用接入',exact:true}).click();
    await page.getByRole('button',{name:'撤销接入',exact:true}).waitFor();
    await page.getByRole('dialog',{name:'高级配置'}).getByRole('button',{name:'关闭',exact:true}).last().click();
    console.log('PASS browser grant and CSRF');
    const csv=(name,count)=>'sourcePointId,name,ioa,typeId\n'+Array.from({length:count},(_,i)=>`P${i+1},${name} ${i+1},${i+1},1\n`).join('');
    for (let i=1;i<=100;++i)
      fs.writeFileSync(path.join(upload,`表 ${i} 127.0.0.${i}.csv`),csv(`遥信 ${i}`,120));
    const seedBatch=stage(path.join(upload,'表 1 127.0.0.1.csv'));
    const seedPlan=await prepare({batchId:seedBatch.batchId,useFilenameIp:true,
      sources:[{fileId:seedBatch.files[0].fileId,port:devicePort}]});
    const seed=await mcp.call('save_draft',{jobId:seedPlan.jobId});
    assert.equal(seed.state,'saved',JSON.stringify(seed));
    assert.equal((await http('publish',{data:{schemaVersion:1,draftId:seed.draftId}})).body.generation,'1');
    const initial=(await http('configuration')).body.configuration;
    initial.destinations=targets;
    const seedPoint=initial.points.find(point=>point.name==='遥信 1 120').id;
    initial.mappings=[
      {destinationId:'iec',address:1000,typeId:1},
      {destinationId:'modbus',address:200,table:'discreteInput',unitId:3,valueEncoding:'boolean',registerCount:1},
      {destinationId:'udp',key:'test-baseline'},
      {destinationId:'ev',key:'test-baseline',monitorIndex:30000},
    ].map(mapping=>({...mapping,id:`seed-${mapping.destinationId}`,pointId:seedPoint,enabled:true}));
    const baseline=(await http('apply',{data:{schemaVersion:1,expectedGeneration:'1',configuration:initial}})).body;
    assert.equal(baseline.generation,'2');

    const batch=stage(upload);
    assert.equal(batch.files.length,100);
    const retry=stage(upload,batch.batchId);
    assert.equal(retry.files[0].fileId,batch.files[0].fileId);
    console.log('PASS 100-file handoff and retry');
    const sources=batch.files.map(file=>({fileId:file.fileId,port:devicePort}));
    const inputs={batchId:batch.batchId,useFilenameIp:true,sources};
    const whole=await prepare({...inputs,selection:rule('wholeBatch',100,'iec')});
    assert.equal(whole.summary.configurationPoints,12000);
    assert.equal(whole.summary.selection.selected,100);
    const rows=await mcp.call('get_job',{jobId:whole.jobId,view:'mappings',limit:100});
    assert.deepEqual([rows.rows[0].row,rows.rows[99].row],[2,101]);
    assert.equal(rows.rows[0].mapping.address,1001);
    assert.deepEqual([rows.rows[0].fileName,rows.rows[99].fileName],['表 1 127.0.0.1.csv','表 1 127.0.0.1.csv']);
    const perFile=await prepare({...inputs,selection:rule('perFile',100,'iec')});
    assert.equal(perFile.summary.selection.selected,10000);
    assert.equal(perFile.summary.addedMappings,10000);
    const first=await mcp.call('get_job',{jobId:perFile.jobId,view:'mappings',limit:1});
    assert.equal(first.rows[0].pointId,rows.rows[0].pointId);
    assert.equal((await http('configuration')).body.generation,'2');

    console.log('PASS whole-batch and per-file point selection');
    const unsentResponse=net.createConnection(path.join(data,'codex-mcp.sock'));
    await once(unsentResponse,'connect');
    const lost=once(unsentResponse,'data');
    unsentResponse.write(JSON.stringify({schemaVersion:1,instanceId,method:'forward_save_draft',
      params:{jobId:whole.jobId}})+'\n');
    await lost;
    unsentResponse.destroy();
    const saved=await mcp.call('get_job',{jobId:whole.jobId});
    assert.equal(saved.state,'saved',JSON.stringify(saved));
    assert.equal(saved.draft.source,'codexMcp');
    assert.equal((await mcp.call('save_draft',{jobId:whole.jobId})).draftId,saved.draftId);
    assert.equal((await mcp.call('get_draft_status',{draftId:saved.draftId})).published,false);

    const viaLogin=await browser.newContext({viewport:{width:1440,height:1000}});
    const review=await viaLogin.newPage();
    review.on('pageerror',error=>console.error('Browser error:',error));
    review.on('response',response=>{
      const url=new URL(response.url());
      if (response.status()>=400 && url.pathname.startsWith('/api/'))
        console.error('Browser HTTP:',response.status(),url.pathname);
    });
    await review.goto(saved.reviewUrl);
    await review.locator('#password').fill('admin123');
    await review.locator('#login-button').click();
    const dialog=review.getByRole('dialog',{name:'核对 Codex 草稿'});
    await dialog.waitFor({timeout:15000}).catch(async error=>{
      console.error('Review URL',review.url(), 'Body', (await review.locator('body').innerText()).slice(0,4500));
      console.error('Setup root', (await review.locator('#engineering-setup-root').evaluate(node=>node.outerHTML)).slice(0,2000));
      throw error;
    });
    await dialog.getByRole('button',{name:'转发映射（100）'}).click();
    await dialog.getByText('IOA 1001 · 类型 1',{exact:false}).first().waitFor();
    assert.equal((await http('configuration')).body.generation,'2');
    await dialog.getByRole('button',{name:'确认并发布'}).click();
    const status=await until(()=>mcp.call('get_draft_status',{draftId:saved.draftId}),
      value=>value.published && value.runtimeMatchesDraft,'published and actual node version',120000);
    assert.equal(status.runtimeGeneration,'3');
    console.log('PASS desktop review link and publication to the local runtime');

    // Web publication wins the CAS against a plan prepared from the old base.
    assert.equal((await mcp.call('save_draft',{jobId:perFile.jobId})).code,'GENERATION_CONFLICT');
    await grant(false);
    assert.equal((await mcp.call('list_context')).code,'MCP_DISABLED');
    await grant(true);
    assert.equal((await mcp.call('get_job',{jobId:perFile.jobId})).code,'JOB_NOT_FOUND');

    fs.writeFileSync(path.join(single,'单表 127.0.0.1.csv'),csv('遥信 1',120));
    const channelId=rows.rows[0].channelId;
    for (const [target,field,expected] of [['modbus','table','discreteInput'],['udp','key',rows.rows[0].pointId],['ev','monitorIndex',1]]) {
      const plan=await prepare({channelIds:[channelId],selection:rule('perFile',1,target)});
      const evidence=await mcp.call('get_job',{jobId:plan.jobId,view:'mappings'});
      assert.equal(evidence.rows[0].mapping[field],expected);
      assert.equal((await mcp.call('save_draft',{jobId:plan.jobId})).state,'saved');
    }
    const retained=await prepare({channelIds:[channelId],selection:rule('perFile',1,'iec')});
    assert.equal(retained.summary.reusedMappings,1);
    assert.equal(retained.summary.addedMappings,0);
    const disabled=await prepare({channelIds:[channelId],selection:rule('perFile',1,'disabled')},'needs_input');
    assert.equal(disabled.rows[0].code,'TARGET_DISABLED');
    const conflict=await prepare({channelIds:[channelId],selection:rule('perFile',1,'iec',
      {nameContains:' 101',startIoa:1001})},'needs_input');
    assert.equal(conflict.rows[0].code,'OUTPUT_IOA_CONFLICT');

    // An unpublished draft can be used as the base for a combined draft.
    const parent=await mcp.call('save_draft',{jobId:retained.jobId});
    const derived=await prepare({baseDraftId:parent.draftId,channelIds:[channelId],selection:rule('perFile',1,'udp')});
    assert.equal(derived.summary.addedMappings,1);
    assert.equal((await mcp.call('save_draft',{jobId:derived.jobId})).state,'saved');

    const extra=path.join(single,'超额 127.0.0.101.csv');
    fs.writeFileSync(extra,csv('额外点',2));
    const extraFile=stage(extra);
    const overBudget=await prepare({batchId:extraFile.batchId,useFilenameIp:true},'needs_input');
    assert.equal(overBudget.rows[0].code,'ACQUISITION_BUDGET_EXCEEDED');

    const broken=path.join(single,'坏表.csv');
    fs.writeFileSync(broken,'unknown,header\nwrong,value\n');
    const brokenBatch=stage(broken);
    const invalid=await prepare({batchId:brokenBatch.batchId},'needs_input');
    assert.equal(invalid.rows[0].code,'SOURCE_ADDRESS_REQUIRED');
    assert.equal((await mcp.call('save_draft',{jobId:invalid.jobId})).code,'PLAN_NOT_READY');
    const malformed=await prepare({batchId:brokenBatch.batchId,
      sources:[{fileId:brokenBatch.files[0].fileId,address:'127.0.0.101'}]},'needs_input');
    assert.ok(malformed.rows[0].message);

    // Temporarily close the management process. The committed receipt can be
    // checked after restart without resending the save tool.
    server.kill('SIGTERM');
    await once(server,'exit');
    server=start(native,args);
    await waitForService();
    const recovered=await mcp.call('get_job',{jobId:saved.jobId});
    assert.equal(recovered.state,'saved');
    assert.equal(recovered.draft.state,'published');
    assert.equal(recovered.sha256,saved.sha256);
    await login();
    const backup=await fetch(origin+'/api/forward-local/v1/backup',{headers:{Cookie:cookie}});
    assert.equal(backup.status,200);
    const preview=await fetch(origin+'/api/forward-local/v1/backup/preview',{
      method:'POST',headers:{Origin:origin,Cookie:cookie,'X-CSRF-Token':csrf,'Content-Type':'application/zip'},
      body:await backup.arrayBuffer(),
    });
    assert.equal(preview.status,200);
    const previewBody=await preview.json();
    assert.equal(previewBody.configuration.channels[0].pointTable.generated.origins !== undefined,true);
    assert.equal(previewBody.configuration.mappings.length,104);
    if (process.env.POWERCOMMSCADA_TEST_PREVIOUS_SERVER) {
      server.kill('SIGTERM');
      await once(server,'exit');
      server=start(process.env.POWERCOMMSCADA_TEST_PREVIOUS_SERVER,[
        '--forward-local','--data-dir',data,'--port',String(port),'--origin',origin,
      ]);
      await until(async()=>{
        try {return (await fetch(origin+'/api/v1/health')).ok;}
        catch {return false;}
      },Boolean,'previous binary reads extended SQLite');
      await login();
      const previous=(await http('configuration')).body;
      assert.equal(previous.generation,'3');
      assert.equal(previous.sha256,saved.sha256);
      assert.equal(previous.configuration.points.length,12000);
      console.log('PASS previous binary reads the extended SQLite store');
    }
    console.log('PASS Forward MCP files, ordering, protocol allocations, grant, desktop review, publication, restart and backup');
  } finally {
    if (browser) await browser.close();
    mcp.process.stdin.end();
    await Promise.all(children.map(async child=>{
      if (child.exitCode!==null || child.signalCode!==null) return;
      child.kill('SIGTERM');
      await Promise.race([once(child,'exit'),delay(7000)]);
      if (child.exitCode===null && child.signalCode===null) child.kill('SIGKILL');
    }));
    fs.rmSync(instance,{recursive:true,force:true});
  }
}

main().catch(error=>{console.error(error);process.exitCode=1;});
