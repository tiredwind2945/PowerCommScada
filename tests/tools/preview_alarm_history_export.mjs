// Isolated production AlarmRuntime fixture. No database or field device.
import http from 'node:http';
import {createRequire} from 'node:module';
import {fileURLToPath} from 'node:url';
import {createRule,withSeverity} from '../../web/features/alarms/model.mjs';
const web=fileURLToPath(new URL('../../web/',import.meta.url)),require=createRequire(`${web}package.json`);
const {build}=require('esbuild');
const result=await build({stdin:{contents:`import React from 'react';import {createRoot} from 'react-dom/client';import {AlarmRuntime} from './features/alarms/AlarmRuntime.jsx';createRoot(document.getElementById('root')).render(<><h1>告警导出隔离测试</h1><p>受控 API；不连接数据库或现场设备。</p><button onClick={()=>fetch('/fixture/deny',{method:'POST'})}>撤销测试导出权限</button><AlarmRuntime context={{projectId:'p',visible:true}}/></>);`,resolveDir:web,loader:'jsx'},bundle:true,write:false,outdir:'/virtual',format:'esm',loader:{'.css':'css'}});
const js=result.outputFiles.find(f=>f.path.endsWith('.js')).text,css=result.outputFiles.find(f=>f.path.endsWith('.css')).text;
let denied=false,storedState={rowVersion:'1',active:true,acknowledged:false,synchronized:true,indeterminate:false,occurrenceId:'occurrence-1'};
const runtimeRule={...withSeverity(createRule('p','r'),'critical'),ruleId:'alarm-1',pointId:'point',nodeId:'node',channelId:'channel',bindingId:'binding',guidance:'核对现场状态'};
const server=http.createServer(async(req,res)=>{
 const url=new URL(req.url,'http://local'),path=url.pathname;
 const send=(body,status=200,type='application/json')=>{res.writeHead(status,{'Content-Type':type,'Cache-Control':'no-store'});res.end(type==='application/json'?JSON.stringify(body):body);};
 if(path==='/')return send('<!doctype html><html lang="zh"><meta charset="utf-8"><title>告警导出隔离测试</title><link rel="stylesheet" href="/app.css"><div id="root"></div><script type="module" src="/app.js"></script></html>',200,'text/html');
 if(path==='/app.js')return send(js,200,'text/javascript');if(path==='/app.css')return send(css,200,'text/css');
 if(path==='/fixture/deny'){denied=true;return send({ok:true});}
 if(path==='/api/v1/alarms/states')return send({schemaVersion:1,projectId:'p',configRevision:'r',states:[{rule:runtimeRule,state:storedState}]});
 if(path==='/api/v1/alarms/shelve'||path==='/api/v2/alarms/shelve'){
  let raw='';for await(const chunk of req)raw+=chunk;const body=JSON.parse(raw);
  if(body.expectedRowVersion!==storedState.rowVersion)return send({message:'版本冲突'},409);
  const seconds=Math.floor(Date.now()/1000);storedState={...storedState,rowVersion:String(Number(storedState.rowVersion)+1),shelvingActive:body.durationSeconds>0,shelving:{...(path.includes('/v2/')?{scope:'rule'}:{}),occurrenceId:path.includes('/v2/')?runtimeRule.ruleId:storedState.occurrenceId,operationId:body.acknowledgementId,operatorId:'fixture-user',reason:body.reason,time:{seconds:String(seconds),nanos:0},until:{seconds:String(seconds+body.durationSeconds),nanos:0}}};
  return send({schemaVersion:1,projectId:'p',configRevision:'r',record:{rule:runtimeRule,state:storedState}});
 }
 if(['/api/v1/alarms/history','/api/v1/alarms/history-export','/api/v2/alarms/history-export'].includes(path)){
  if(denied && path.endsWith('history-export'))return send({message:'测试：导出权限已撤销'},403);
  const q=url.searchParams,pointId=q.get('pointId'),filters={from:{seconds:q.get('fromSeconds'),nanos:Number(q.get('fromNanos'))},through:{seconds:q.get('throughSeconds'),nanos:Number(q.get('throughNanos'))},timeBasis:q.get('timeBasis'),configRevision:q.get('configRevision'),ruleId:q.get('ruleId'),transitionKind:q.get('transitionKind'),afterOrdinal:q.get('afterOrdinal'),limit:Number(q.get('limit'))};
  const rule={...withSeverity(createRule('p','r'),'critical'),ruleId:'alarm-1',pointId,nodeId:'node',channelId:'channel',bindingId:'binding',guidance:'核对现场状态\n<img src=x> =SUM(A1)'};
  const transition={transitionId:'transition-1',occurrenceId:'occurrence-1',projectId:'p',ruleId:'alarm-1',ruleVersion:'v1',configRevision:'r',pointId,kind:'activated',inputId:'input-1',operatorId:'',sequence:'1',identity:{projectId:'p',nodeId:'node',instanceId:'instance',configRevision:'r',streamId:'stream'},point:{pointId,bindingId:'binding',channelId:'channel',sourceGeneration:'1',value:{kind:'singlePoint',value:true},quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:{protocol:'iec104',bits:'18446744073709551615'}},sourceTime:null,receivedTime:filters.from},processedTime:filters.from};
  const page={schemaVersion:1,projectId:'p',pointId,filters,events:[{ordinal:'1',rule,transition}],scannedCount:1,scannedThroughOrdinal:'1',nextAfterOrdinal:null,ordering:'ordinal'};
  if(path==='/api/v2/alarms/history-export'){
   page.nextAfterOrdinal='1';
   const last={...page,filters:{...filters,afterOrdinal:'1'},events:[{ordinal:'2',rule,transition:{...transition,transitionId:'transition-2'}}],scannedThroughOrdinal:'2',nextAfterOrdinal:null};
   return send({schemaVersion:2,projectId:'p',pointId,consistency:'databaseSnapshot',complete:true,recordCount:2,scannedCount:2,pages:[page,last]});
  }
  return send(page);
 }
 send({message:'not found'},404);
});
server.listen(0,'127.0.0.1',()=>console.log(`History export fixture: http://127.0.0.1:${server.address().port}`));
