// Isolated production editor/runtime. API fixtures are supplied by Playwright.
import http from 'node:http';
import {createRequire} from 'node:module';
import {fileURLToPath} from 'node:url';
const web=fileURLToPath(new URL('../../web/',import.meta.url)),require=createRequire(`${web}package.json`);
const {build}=require('esbuild');
const result=await build({stdin:{contents:`import React from 'react';import {createRoot} from 'react-dom/client';import {AlarmEditor} from './features/alarms/AlarmEditor.jsx';import {AlarmRuntime} from './features/alarms/AlarmRuntime.jsx';createRoot(document.getElementById('root')).render(<><h1>条件抑制隔离验证</h1><p>正式组件与受控 API，不连接数据库或现场设备。</p><AlarmEditor context={{projectId:'p',revisionId:'r',csrfToken:'fixture',editable:true,visible:true}}/><AlarmRuntime context={{projectId:'p',csrfToken:'fixture',visible:true}}/></>);`,resolveDir:web,loader:'jsx'},bundle:true,write:false,outdir:'/virtual',format:'esm',loader:{'.css':'css'}});
const js=result.outputFiles.find(f=>f.path.endsWith('.js')).text,css=result.outputFiles.find(f=>f.path.endsWith('.css')).text;
http.createServer((req,res)=>{
 const path=new URL(req.url,'http://local').pathname;
 if(path==='/app.js'){res.writeHead(200,{'Content-Type':'text/javascript'});return res.end(js);}
 if(path==='/app.css'){res.writeHead(200,{'Content-Type':'text/css'});return res.end(css);}
 if(path!=='/'){res.writeHead(404);return res.end();}
 res.writeHead(200,{'Content-Type':'text/html; charset=utf-8'});res.end('<!doctype html><html lang="zh"><meta charset="utf-8"><title>条件抑制隔离验证</title><link rel="stylesheet" href="/app.css"><div id="root"></div><script type="module" src="/app.js"></script></html>');
}).listen(0,'127.0.0.1',function(){console.log(`Conditional inhibition fixture: http://127.0.0.1:${this.address().port}`);});
