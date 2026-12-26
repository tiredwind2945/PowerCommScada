#!/usr/bin/env node
// Invoked by the disposable MySQL integration test; all API calls use Qt HTTP.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const {chromium}=require('playwright');
(async()=>{
 if(process.argv[2]==='--prepare'){
  const root=path.resolve(__dirname,'../../web'),out=process.argv[3];fs.mkdirSync(out,{recursive:true});
  const {build}=require(require.resolve('esbuild',{paths:[root]}));
  await build({stdin:{resolveDir:root,loader:'jsx',contents:`import React from 'react';import {createRoot} from 'react-dom/client';import {Iec104ChannelSelection} from './features/forwarding/Iec104ChannelSelection.jsx';import {createForwardingClient} from './features/forwarding/client.mjs';import {createScadaPointClient} from './features/points/scada-client.mjs';import {planIec104ChannelBatch} from './features/forwarding/select-points.mjs';import {createSetupClient,readSetupFile} from './features/project/setup-client.mjs';import {readDraftAcquisitionPointTable,readDraftForwardingPointTable} from './features/project/local-point-table-export.mjs';import './features/forwarding/forwarding.css';import './workspaces/engineering/engineering.css';
  const cfg=window.fixture,client=createForwardingClient(cfg),pointClient=createScadaPointClient(cfg);const selected={destinationId:'target-1',nodeId:'node-1',protocol:'iec104Server'};const mappings=[{destinationId:'target-1',sourcePointId:'old',expectedPointType:'single_point',iec104Address:{ioa:10}}];window.applied=null;window.verifyKinds=async()=>{const results=[];for(const kind of ['signal','measurement']){const page=await pointClient.page(cfg.revisionId,{channelId:'channel-1',kind,expectedRevisionRowVersion:cfg.revisionRowVersion});results.push([kind,page.totalCount,page.points.map(p=>p.type)]);}return results;};window.verifyExports=async()=>{const setupClient=createSetupClient(cfg),setup=await setupClient.read(cfg.revisionId),draft=await client.draft();const common={revisionId:cfg.revisionId,revisionRowVersion:cfg.revisionRowVersion,setupClient};const acquisition=await readDraftAcquisitionPointTable({...common,source:setup.setup.sources[0],setupRowVersion:setup.setupRowVersion,pointClient});const forwarding=await readDraftForwardingPointTable({...common,targetId:'dispatch',configurationRowVersion:draft.configurationRowVersion,contentSha256:draft.contentSha256,forwardingClient:client});return [acquisition.content.includes('Temperature')&&acquisition.content.includes('风机故障'),forwarding.content.includes('风机故障')&&forwarding.content.includes('\"201\"')];};
  window.verifyFileChecks=async()=>{const setupClient=createSetupClient(cfg),results=[];for(const [name,text] of [['valid.csv','name,typeId,ioa\\nSwitch,1,1\\nVoltage,13,2\\n'],['invalid.csv','name,typeId\\nSwitch,1\\nBroken,invalid\\n']]){const file={...await readSetupFile(new File([text],name)),autoRecognize:true,ioaStart:1};const report=await setupClient.checkPointFile({channelId:'channel-1',file});results.push({valid:report.valid,headers:report.files[0].headers.length,rows:report.issues.map(issue=>issue.row),generationEligible:report.generationEligible});}return results;};
  createRoot(document.getElementById('root')).render(<Iec104ChannelSelection selected={selected} mappings={mappings} ranges={[]} channels={[{channelId:'channel-1',nodeId:'node-1',name:'装置一'}]} client={client} page={{revisionRowVersion:cfg.revisionRowVersion}} editable busy={false} onApply={async options=>{window.applied=planIec104ChannelBatch({destination:selected,mappings,...options}).rows.map(row=>[row.point.name,row.outputIoa]);return '';}}/>);`},bundle:true,outfile:path.join(out,'fixture.js'),format:'esm',logLevel:'silent'});
  return;
 }
 const [origin,business]=process.argv.slice(2),width=business==='central'?390:1366;
 const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome',args:['--no-sandbox','--disable-dev-shm-usage']});
 try{
  const page=await browser.newPage({viewport:{width,height:844}}),errors=[],responses=[];page.on('pageerror',e=>errors.push(e.message));page.on('response',r=>{if(r.url().includes('/api/'))responses.push([new URL(r.url()).pathname,r.status()]);});
  await page.goto(origin);await page.getByRole('checkbox',{name:'装置一',exact:true}).check();
  await page.getByText('points.csv',{exact:true}).first().waitFor();
  await page.getByLabel('结束点号',{exact:true}).fill('2');await page.getByRole('button',{name:'生成编号预览'}).click();await page.getByRole('button',{name:'应用到转发点表'}).click();await page.waitForFunction(()=>window.applied!==null);
  assert.deepEqual(await page.evaluate(()=>window.applied),[['风机故障',11]]);
  assert.deepEqual(await page.evaluate(()=>window.verifyKinds()),[['signal',1,['single_point']],['measurement',1,['analog']]]);
  assert.deepEqual(await page.evaluate(()=>window.verifyExports()),[true,true]);
  const checks=await page.evaluate(()=>window.verifyFileChecks());assert.equal(checks[0].valid,true);assert.equal(checks[0].headers,3);assert.equal(checks[0].generationEligible,false);assert.equal(checks[1].valid,false);assert.ok(checks[1].rows.includes(3));
  assert.ok(responses.some(([url,status])=>url==='/api/v1/forwarding/sources/page'&&status===200));assert.ok(responses.filter(([url,status])=>url==='/api/v1/draft-points/list'&&status===200).length>=2);assert.deepEqual(errors,[]);
  console.log(JSON.stringify({business,width,realBeastHttp:true,realMySql:true,originalOrderRange:true,pointKindFilter:true,savedDraftCsv:true,sharedFileCheck:true,passed:true}));
 }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
