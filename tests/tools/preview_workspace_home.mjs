// Local visual fixture only: serves the production shell with synthetic sessions.
// Never connects to devices, databases or a running SCADA/Forward service.
import http from 'node:http';
import fs from 'node:fs/promises';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const port = Number(process.env.POWERCOMM_HOME_PREVIEW_PORT || 18110);
const projectSetupReview = process.env.POWERCOMM_HOME_PREVIEW_FLOW === 'project-setup';
const entries = [
  {id:'ops',name:'运行监控',entryPath:'/ops'},
  {id:'engineering',name:'工程配置',entryPath:'/engineering'},
  {id:'diagnostics',name:'调试维护',entryPath:'/diagnostics'}
];
const modes = {full:entries,forward:entries.slice(1),single:entries.slice(0,1),none:[]};
const pages = new Set(['/','/login','/workspaces','/password','/ops','/engineering','/diagnostics']);
const assets = new Map([
  ['/assets/project-setup.js',['web/prototypes/project-setup-review/app.js','text/javascript; charset=utf-8']],
  ['/assets/project-setup-model.mjs',['web/prototypes/project-setup-review/model.mjs','text/javascript; charset=utf-8']],
  ['/assets/project-setup-quick.mjs',['web/prototypes/project-setup-review/quick-flow.mjs','text/javascript; charset=utf-8']],
  ['/assets/project-setup-runtime.js',['web/prototypes/project-setup-review/runtime-review.mjs','text/javascript; charset=utf-8']],
  ['/assets/project-setup-runtime.css',['web/prototypes/project-setup-review/runtime-review.css','text/css; charset=utf-8']],
  ['/assets/project-setup.css',['web/prototypes/project-setup-review/styles.css','text/css; charset=utf-8']],
  ['/assets/engineering-review.js',['web/dist/engineering-review/engineering-review.js','text/javascript; charset=utf-8']],
  ['/assets/engineering-review.css',['web/dist/engineering-review/engineering-review.css','text/css; charset=utf-8']],
  ['/assets/channel-ui.js',['web/dist/channels/channel-ui.js','text/javascript; charset=utf-8']],
  ['/assets/channel-ui.css',['web/dist/channels/channel-ui.css','text/css; charset=utf-8']],
  ...['home-brand.png','buildings.svg','monitor.svg','gear.svg','wrench.svg','user.svg','arrow-right.svg','arrow-right-white.svg','info.svg'].map(name=>
    ['/assets/home/'+name,['web/shell/assets/'+name,name.endsWith('.png')?'image/png':'image/svg+xml']]),
  ...['devices','points','forward','plus','search','chevron','down','gear','info','arrow','back','copy','trash','close','check'].map(name=>
    ['/assets/engineering-icons/'+name+'.svg',['web/workspaces/engineering/review-assets/'+name+'.svg','image/svg+xml']])
]);
const commonHeaders = {
  'Cache-Control':'no-store','X-Content-Type-Options':'nosniff',
  'Referrer-Policy':'no-referrer','Cross-Origin-Resource-Policy':'same-origin'
};
const csp = "default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; connect-src 'self' ws: wss:; base-uri 'none'; frame-ancestors 'none'; form-action 'self'";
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
        let html=await fs.readFile(path.join(root,'web/prototypes/aux-control-review/index.html'),'utf8');
        html=html.replace('<html lang="zh-CN"','<html class="review-gated" lang="zh-CN"');
        html=html.replace('</head>','<link rel="stylesheet" href="/assets/project-setup-runtime.css"><script type="module" src="/assets/project-setup-runtime.js"></script></head>');
        send(res,200,'text/html; charset=utf-8',html,{'Content-Security-Policy':csp.replace("style-src 'self'","style-src 'self' 'unsafe-inline'"),'X-Frame-Options':'DENY'});return;
      }
      if(!/^(?:[a-z0-9-]+\.(?:css|js)|assets\/[a-zA-Z0-9._-]+\.(?:svg|png|jpg|webp))$/.test(relative)) {
        send(res,404,'text/plain; charset=utf-8','Preview asset unavailable');return;
      }
      const extension=path.extname(relative);
      const types={'.css':'text/css; charset=utf-8','.js':'text/javascript; charset=utf-8','.svg':'image/svg+xml','.png':'image/png','.jpg':'image/jpeg','.webp':'image/webp'};
      send(res,200,types[extension],await fs.readFile(path.join(root,'web/prototypes/aux-control-review',relative)));return;
    }
    if(req.method==='GET' && pages.has(url.pathname)) {
      if(url.pathname==='/engineering') {
        let html=await fs.readFile(path.join(root,projectSetupReview
          ? 'web/prototypes/project-setup-review/index.html' : 'web/workspaces/engineering/review.html'),'utf8');
        html=html.replace('data-review-product="SCADA"',`data-review-product="${mode==='forward'?'FORWARD':'SCADA'}"`);
        send(res,200,'text/html; charset=utf-8',html,{'Content-Security-Policy':csp,'X-Frame-Options':'DENY',...(!stored?{'Set-Cookie':cookie('full')}:{})});return;
      }
      let html=await fs.readFile(path.join(root,'web/shell/index.html'),'utf8');
      html=html.replace('<span id="footer-status">统一工作区入口</span>','<span id="footer-status">页面预览 · 示例会话</span>');
      send(res,200,'text/html; charset=utf-8',html,{'Content-Security-Policy':csp,'X-Frame-Options':'DENY',...(!stored?{'Set-Cookie':cookie('full')}:{})});return;
    }
    if(req.method==='GET' && url.pathname==='/assets/login.css') {
      const css=await Promise.all(['login.css','workspace-home.css'].map(name=>fs.readFile(path.join(root,'web/shell',name),'utf8')));
      send(res,200,'text/css; charset=utf-8',css.join('\n'));return;
    }
    if(req.method==='GET' && url.pathname==='/assets/login.js') {
      const js=await Promise.all(['web/shared/communication-inputs/browser.js','web/shell/login.js'].map(name=>fs.readFile(path.join(root,name),'utf8')));
      // Review-only bridge: the production native shell keeps its real engineering route.
      // Only this isolated fixture loads the new review workspace as a full document.
      let script=js.join('\n').replace('function navigate(path, replace = false) {',
        'function navigate(path, replace = false) { if (path === "/engineering") { window.location.assign(path); return; }');
      if(projectSetupReview) script=script.replace('配置采集设备、点表和转发','创建当前工程，配置采集与业务');
      send(res,200,'text/javascript; charset=utf-8',script);return;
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
