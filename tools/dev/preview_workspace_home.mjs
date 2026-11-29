// Local visual fixture only: serves the production shell with synthetic sessions.
// Never connects to devices, databases or a running SCADA/Forward service.
import http from 'node:http';
import fs from 'node:fs/promises';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const buildRoot = path.join(root, 'web/dist/scada');
const build = JSON.parse(await fs.readFile(path.join(buildRoot, 'web-build.json'), 'utf8'));
const productionAssets = new Map(build.assets.map(item => [item.url,item]));
const port = Number(process.env.POWERCOMM_HOME_PREVIEW_PORT || 18110);
const projectSetupReview = process.env.POWERCOMM_HOME_PREVIEW_FLOW === 'project-setup';
const auxiliaryPrototype = path.join(root, 'web/dev/prototypes/aux-control-review-v2');
const entries = [
  {id:'ops',name:'运行监控',entryPath:'/ops'},
  {id:'engineering',name:'工程配置',entryPath:'/engineering'},
  {id:'diagnostics',name:'调试维护',entryPath:'/diagnostics'}
];
const modes = {full:entries,forward:entries.slice(1),single:entries.slice(0,1),none:[]};
const pages = new Set(['/','/login','/workspaces','/password','/ops','/engineering','/diagnostics']);
const assets = new Map([
  ['/assets/project-setup.js',['web/dev/prototypes/project-setup-review/app.js','text/javascript; charset=utf-8']],
  ['/assets/project-setup-model.mjs',['web/dev/prototypes/project-setup-review/model.mjs','text/javascript; charset=utf-8']],
  ['/assets/project-setup-quick.mjs',['web/dev/prototypes/project-setup-review/quick-flow.mjs','text/javascript; charset=utf-8']],
  ['/assets/project-setup-runtime.js',['web/dev/prototypes/project-setup-review/runtime-review.mjs','text/javascript; charset=utf-8']],
  ['/assets/project-setup-runtime.css',['web/dev/prototypes/project-setup-review/runtime-review.css','text/css; charset=utf-8']],
  ['/assets/project-setup.css',['web/dev/prototypes/project-setup-review/styles.css','text/css; charset=utf-8']],
  ['/assets/engineering-review.js',['web/dist/engineering-review/engineering-review.js','text/javascript; charset=utf-8']],
  ['/assets/engineering-review.css',['web/dist/engineering-review/engineering-review.css','text/css; charset=utf-8']],
  ...['home-brand.png','buildings.svg','monitor.svg','gear.svg','wrench.svg','user.svg','arrow-right.svg','arrow-right-white.svg','info.svg'].map(name=>
    ['/assets/home/'+name,['web/shell/assets/'+name,name.endsWith('.png')?'image/png':'image/svg+xml']]),
  ...['devices','points','forward','plus','search','chevron','down','gear','info','arrow','back','copy','trash','close','check'].map(name=>
    ['/assets/engineering-icons/'+name+'.svg',['web/workspaces/engineering/review-assets/'+name+'.svg','image/svg+xml']])
]);
const commonHeaders = {
  'Cache-Control':'no-store','X-Content-Type-Options':'nosniff',
  'Referrer-Policy':'no-referrer','Cross-Origin-Resource-Policy':'same-origin'
};
const csp = "default-src 'self'; script-src 'self'; worker-src 'self'; style-src 'self'; img-src 'self' data:; connect-src 'self' ws: wss:; base-uri 'none'; frame-ancestors 'none'; form-action 'self'";
function send(res,status,type,body,headers={}) {
  res.writeHead(status,{...commonHeaders,'Content-Type':type,...headers});res.end(body);
}
function json(res,status,body,headers={}) {send(res,status,'application/json; charset=utf-8',JSON.stringify(body),headers);}
const cookie = mode => `home-preview=${mode}; Path=/; HttpOnly; SameSite=Strict`;
function session(mode) {
  return {schemaVersion:'1',csrfToken:'preview-only',user:{userId:'preview-engineer',username:'preview',displayName:'工程员'},
    availableWorkspaces:modes[mode] || [],authzVersion:'1'};
}
const server = http.createServer(async(req,res)=>{
  try {
    const url = new URL(req.url,'http://127.0.0.1');
    const stored = /(?:^|;\s*)home-preview=([a-z]+)/.exec(req.headers.cookie || '')?.[1];
    const mode = stored || 'full';
    const previewMode = /^\/preview\/(full|forward|single|none)$/.exec(url.pathname)?.[1];
    if(req.method==='GET' && previewMode){res.writeHead(302,{...commonHeaders,'Set-Cookie':cookie(previewMode),Location:'/login'});res.end();return;}
    if(req.method==='GET' && projectSetupReview && url.pathname.startsWith('/review/auxiliary/')) {
      if(!modes[mode]?.some(entry=>entry.id==='ops')) { send(res,403,'text/plain; charset=utf-8','Preview workspace unavailable'); return; }
      const relative=url.pathname.slice('/review/auxiliary/'.length);
      if(!relative) {
        let html=await fs.readFile(path.join(auxiliaryPrototype,'index.html'),'utf8');
        html=html.replace('<html lang="zh-CN"','<html class="review-gated" lang="zh-CN"');
        html=html.replace('</head>','<link rel="stylesheet" href="/assets/project-setup-runtime.css"><script type="module" src="/assets/project-setup-runtime.js"></script></head>');
        send(res,200,'text/html; charset=utf-8',html,{'Content-Security-Policy':csp.replace("style-src 'self'","style-src 'self' 'unsafe-inline'"),'X-Frame-Options':'DENY'});return;
      }
      if(!/^(?:[a-z0-9-]+\.(?:css|m?js)|assets\/[a-zA-Z0-9._-]+\.(?:svg|png|jpg|webp))$/.test(relative)) {
        send(res,404,'text/plain; charset=utf-8','Preview asset unavailable');return;
      }
      const extension=path.extname(relative);
      const types={'.css':'text/css; charset=utf-8','.js':'text/javascript; charset=utf-8','.mjs':'text/javascript; charset=utf-8','.svg':'image/svg+xml','.png':'image/png','.jpg':'image/jpeg','.webp':'image/webp'};
      send(res,200,types[extension],await fs.readFile(path.join(auxiliaryPrototype,relative)));return;
    }
    if(req.method==='GET' && projectSetupReview && modes[mode]?.some(entry=>entry.id==='ops')
      && /^\/features\/auxiliary\/(?:device-cards\/(?:card-renderer|device-visuals)|point-budget|environment-overview(?:-render)?|navigation)\.mjs$/.test(url.pathname)) {
      send(res,200,'text/javascript; charset=utf-8',await fs.readFile(path.join(root,'web',url.pathname.slice(1))));return;
    }
    if(req.method==='GET' && pages.has(url.pathname)) {
      if(url.pathname==='/engineering') {
        let html=await fs.readFile(path.join(root,projectSetupReview
          ? 'web/dev/prototypes/project-setup-review/index.html' : 'web/workspaces/engineering/review.html'),'utf8');
        html=html.replace('data-review-product="SCADA"',`data-review-product="${mode==='forward'?'FORWARD':'SCADA'}"`);
        send(res,200,'text/html; charset=utf-8',html,{'Content-Security-Policy':csp,'X-Frame-Options':'DENY',...(!stored?{'Set-Cookie':cookie('full')}:{})});return;
      }
      const html=await fs.readFile(path.join(buildRoot,'index.html'),'utf8');
      send(res,200,'text/html; charset=utf-8',html,{'Content-Security-Policy':csp,'X-Frame-Options':'DENY',...(!stored?{'Set-Cookie':cookie('full')}:{})});return;
    }
    if(req.method==='GET' && productionAssets.has(url.pathname)) {
      const item=productionAssets.get(url.pathname);
      send(res,200,item.mimeType,await fs.readFile(path.join(buildRoot,item.url.slice(1))));return;
    }
    if(req.method==='GET' && url.pathname==='/api/v1/web/host') {
      json(res,200,{schemaVersion:'1',webContractVersion:'1',hostKind:'scada',authKind:'sessionCookie',serviceVersion:'preview'});return;
    }
    if(req.method==='GET' && url.pathname==='/api/v1/web/context') {
      json(res,mode==='out'?401:200,mode==='out'?{code:'SESSION_REQUIRED'}:{schemaVersion:'1',hostKind:'scada',configAuthority:'scadaProject',authzVersion:'1',workspaces:modes[mode]||[],modules:build.modules});return;
    }
    if(req.method==='GET' && assets.has(url.pathname)) {
      const [file,type]=assets.get(url.pathname);send(res,200,type,await fs.readFile(path.join(root,file)));return;
    }
    if(req.method==='GET' && url.pathname==='/api/v1/auth/me') {
      json(res,mode==='out'?401:200,mode==='out'?{code:'SESSION_REQUIRED'}:session(mode));return;
    }
    if(req.method==='POST' && url.pathname==='/api/v1/auth/login') {
      // Deliberately synthetic; no submitted credentials are logged or persisted.
      for await (const chunk of req) { /* drain fixture request */ }
      const next=mode==='out'?'full':mode;json(res,200,session(next),{'Set-Cookie':cookie(next)});return;
    }
    if(req.method==='POST' && url.pathname==='/api/v1/auth/logout') {
      json(res,200,{schemaVersion:'1'},{'Set-Cookie':cookie('out')});return;
    }
    if(req.method==='GET' && url.pathname==='/api/v1/projects') {
      json(res,200,{schemaVersion:'1',projects:[],nextAfterProjectId:null});return;
    }
    if(url.pathname.startsWith('/api/')) {
      json(res,403,{code:'PREVIEW_ONLY',message:'本页面用于界面评审，未连接实际业务服务。'});return;
    }
    send(res,404,'text/plain; charset=utf-8','Not found');
  } catch {
    send(res,500,'text/plain; charset=utf-8','Preview asset unavailable');
  }
});
server.listen(port,'127.0.0.1',()=>console.log(`Web UI review: http://127.0.0.1:${port}/workspaces · /engineering (synthetic sessions only)`));
