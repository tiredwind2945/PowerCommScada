// Isolated browser fixture for the production AlarmEditor. No real DB or device.
// Run: node tests/tools/preview_alarm_workflow.mjs
import http from 'node:http';
import {createRequire} from 'node:module';
import {fileURLToPath} from 'node:url';
const web=fileURLToPath(new URL('../../web/',import.meta.url));
const require=createRequire(`${web}package.json`);
const {build}=require('esbuild');
const result=await build({stdin:{contents:`
import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {AlarmEditor} from './features/alarms/AlarmEditor.jsx';
function Fixture(){const [refresh,setRefresh]=useState(0);return <><h1>告警配置隔离测试</h1><p>受控 API 响应；不连接数据库或现场设备。</p><div>{[['deny','下次设备读取拒绝'],['conflict','下次保存版本冲突'],['bump','递增服务端版本']].map(([mode,label])=><button key={mode} onClick={()=>fetch('/fixture/'+mode,{method:'POST'})}>{label}</button>)}</div><AlarmEditor context={{projectId:'p',revisionId:'d',csrfToken:'fixture',visible:true,editable:true,refreshVersion:refresh,onChanged:()=>setRefresh(v=>v+1)}}/></>};
createRoot(document.getElementById('root')).render(<Fixture/>);`,resolveDir:web,loader:'jsx'},bundle:true,write:false,outdir:'/virtual',format:'esm',loader:{'.css':'css'}});
const js=result.outputFiles.find(file=>file.path.endsWith('.js')).text,css=result.outputFiles.find(file=>file.path.endsWith('.css')).text;
const integerSource=process.argv.includes('--integer');
let revision=7,rules=[],deny=false,conflict=false;
const directory={schemaVersion:1,projectId:'p',stations:[{stationId:'station',name:'测试站',code:'',description:''}],areas:[],equipment:[{equipmentId:'e',stationId:'station',areaId:'',name:'环境温度',category:'aux.sensor.v1',code:'',description:'',configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots:[{slotId:'temperature',name:'温度',required:true,allowedPointTypes:['analog'],unit:'℃'}],pointBindings:[{bindingId:'equipment-binding',slotId:'temperature',pointId:'point'}]}]};
const server=http.createServer(async(req,res)=>{
 const path=new URL(req.url,'http://local').pathname;
 const send=(body,status=200,type='application/json')=>{res.writeHead(status,{'Content-Type':type,'Cache-Control':'no-store'});res.end(type==='application/json'?JSON.stringify(body):body);};
 if(path==='/')return send('<!doctype html><html lang="zh"><meta charset="utf-8"><title>告警配置隔离测试</title><link rel="stylesheet" href="/app.css"><div id="root"></div><script type="module" src="/app.js"></script></html>',200,'text/html');
 if(path==='/app.js')return send(js,200,'text/javascript');
 if(path==='/app.css')return send(css,200,'text/css');
 if(path==='/fixture/deny'){deny=true;return send({ok:true});}
 if(path==='/fixture/conflict'){conflict=true;return send({ok:true});}
 if(path==='/fixture/bump'){revision++;return send({ok:true});}
 const common={schemaVersion:1,projectId:'p',revisionId:'d',revisionRowVersion:String(revision)};
 if(path==='/api/v1/equipment/draft'){if(deny){deny=false;return send({message:'测试：设备目录读取权限已撤销'},403);}return send({...common,rowVersion:'1',directory});}
 if(path==='/api/v1/alarms/draft'){
  if(req.method==='PUT'){
   let raw='';for await(const chunk of req){raw+=chunk;if(raw.length>100000)return send({message:'too large'},413);}
   const input=JSON.parse(raw);
   if(conflict||input.expectedRevisionRowVersion!==String(revision)){conflict=false;return send({message:'测试：草稿版本冲突，请刷新'},409);}
   if(req.headers['x-csrf-token']!=='fixture')return send({message:'missing CSRF'},403);
   const record={rule:input.rule,enabled:input.enabled,rowVersion:String(Number(input.expectedRuleRowVersion)+1)};
   rules=[...rules.filter(item=>item.rule.ruleId!==record.rule.ruleId),record];revision++;
   return send({...common,revisionRowVersion:String(revision),record});
  }
  return send({...common,rules});
 }
 if(path==='/api/v1/draft-points/list')return send({...common,schemaVersion:'1',points:[{pointId:'point',name:'环境温度测点',type:'analog',unit:'℃',rowVersion:'1',iec104Inputs:[{bindingId:'input',channelId:'channel',ioa:1,typeId:integerSource?11:13,enabled:true}],historyPolicy:null}],nextAfterPointId:null});
 if(path==='/api/v1/draft-channels/list')return send({...common,schemaVersion:'1',channels:[{channelId:'channel',nodeId:'node',protocolId:'iec104',role:'acquisition',enabled:true,rowVersion:'1',iec104Client:{remoteAddress:'127.0.0.1',port:2404,localAddress:'',commonAddress:1,stationTimeZone:'',autoReconnect:true,reconnectIntervalMs:5000,automaticGeneralInterrogation:true}}],nextAfterChannelId:null});
 send({message:'not found'},404);
});
server.listen(0,'127.0.0.1',()=>console.log(`Alarm fixture: http://127.0.0.1:${server.address().port}`));
