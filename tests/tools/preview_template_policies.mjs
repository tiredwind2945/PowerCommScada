// Production equipment editor, controlled API only. No database or field traffic.
import http from 'node:http';
import {createRequire} from 'node:module';
import {fileURLToPath} from 'node:url';
const web=fileURLToPath(new URL('../../web/',import.meta.url)),require=createRequire(`${web}package.json`);
const {build}=require('esbuild');
const result=await build({stdin:{contents:`import React,{useState} from 'react';import {createRoot} from 'react-dom/client';import {EquipmentWorkspace} from './workspaces/engineering/EquipmentWorkspace.jsx';
function Fixture(){const [key,remount]=useState(0),[epoch,setEpoch]=useState(1),[open,setOpen]=useState(true);window.policyFixture={remount:()=>{setOpen(false);remount(v=>v+1);},revoke:()=>setEpoch(v=>v+1)};return <><h1>模板角色策略隔离验证</h1><p>正式工程组件，受控API，无数据库或现场连接。</p><EquipmentWorkspace key={key} context={{projectId:'template-project',revisionId:'draft',actorUserId:'engineer',epoch,refreshVersion:0,csrfToken:'fixture',editable:true,visible:true,openReference:open?{equipmentId:'water'}:undefined}}/></>;}
createRoot(document.getElementById('root')).render(<Fixture/>);`,resolveDir:web,loader:'jsx'},bundle:true,write:false,outdir:'/virtual',format:'esm',loader:{'.css':'css','.svg':'text'},define:{'import.meta.glob':'fixtureGlob'},banner:{js:'const fixtureGlob=()=>({});'}});
const js=result.outputFiles.find(f=>f.path.endsWith('.js')).text,css=result.outputFiles.find(f=>f.path.endsWith('.css')).text;
http.createServer((req,res)=>{const path=new URL(req.url,'http://local').pathname;
 if(path==='/app.js'){res.writeHead(200,{'Content-Type':'text/javascript'});return res.end(js);}
 if(path==='/app.css'){res.writeHead(200,{'Content-Type':'text/css'});return res.end(css);}
 if(path!=='/'){res.writeHead(404);return res.end();}
 res.writeHead(200,{'Content-Type':'text/html; charset=utf-8'});res.end('<!doctype html><html lang="zh"><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>角色策略验证</title><link rel="stylesheet" href="/app.css"><div id="root"></div><script type="module" src="/app.js"></script></html>');
}).listen(0,'127.0.0.1',function(){console.log(`Template policy fixture: http://127.0.0.1:${this.address().port}`);});
