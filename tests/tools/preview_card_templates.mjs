// Production equipment editor with controlled API; no database or field connection.
import http from 'node:http';
import {createRequire} from 'node:module';
import {fileURLToPath} from 'node:url';
const web=fileURLToPath(new URL('../../web/',import.meta.url)),require=createRequire(`${web}package.json`);
const {build}=require('esbuild');
const result=await build({stdin:{contents:`import React from 'react';import {createRoot} from 'react-dom/client';import {EquipmentWorkspace} from './workspaces/engineering/EquipmentWorkspace.jsx';createRoot(document.getElementById('root')).render(<><h1>内置设备模板迁移隔离验证</h1><p>正式工程组件与受控 API，无数据库或现场连接。</p><EquipmentWorkspace context={{projectId:'template-project',revisionId:'draft',actorUserId:'engineer',epoch:1,csrfToken:'fixture',editable:true,visible:true,openReference:{equipmentId:'water'}}}/></>);`,resolveDir:web,loader:'jsx'},bundle:true,write:false,outdir:'/virtual',format:'esm',loader:{'.css':'css','.svg':'text'},define:{'import.meta.glob':'fixtureGlob'},banner:{js:'const fixtureGlob=()=>({});'}});
const js=result.outputFiles.find(f=>f.path.endsWith('.js')).text,css=result.outputFiles.find(f=>f.path.endsWith('.css')).text;
http.createServer((req,res)=>{
  const path=new URL(req.url,'http://local').pathname;
  if(path==='/app.js'){res.writeHead(200,{'Content-Type':'text/javascript'});return res.end(js);}
  if(path==='/app.css'){res.writeHead(200,{'Content-Type':'text/css'});return res.end(css);}
  if(path!=='/'){res.writeHead(404);return res.end();}
  res.writeHead(200,{'Content-Type':'text/html; charset=utf-8'});res.end('<!doctype html><html lang="zh"><meta charset="utf-8"><title>设备模板迁移验证</title><link rel="stylesheet" href="/app.css"><div id="root"></div><script type="module" src="/app.js"></script></html>');
}).listen(0,'127.0.0.1',function(){console.log(`Card template fixture: http://127.0.0.1:${this.address().port}`);});
