#!/usr/bin/env node
// Manual browser fixture server; use CUA to exercise the real controller.
const fs=require('node:fs'),path=require('node:path'),http=require('node:http'),os=require('node:os');
const root=path.resolve(__dirname,'../..');
const {build}=require(require.resolve('esbuild',{paths:[path.join(root,'web')]}));
(async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'oneclick-controller-'));
 await build({entryPoints:[path.join(__dirname,'fixtures/one-click-publication.jsx')],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',loader:{'.html':'text'},logLevel:'silent'});
 const server=http.createServer((req,res)=>{
  if(req.url==='/app.js'||req.url==='/app.css'){res.setHeader('Content-Type',req.url.endsWith('js')?'application/javascript':'text/css');res.end(fs.readFileSync(path.join(dir,req.url)));return;}
  res.setHeader('Content-Type','text/html');res.end('<!doctype html><meta charset="utf-8"><title>隔离发布流程验证</title><link rel="stylesheet" href="/app.css"><h1>仅验证流程，无真实设备下发</h1><pre id="fixture-result"></pre><main id="fixture"></main><script src="/app.js"></script>');
 });
 server.listen(0,'127.0.0.1',()=>console.log('Fixture URL: http://127.0.0.1:'+server.address().port));
})();
