"use strict";
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {createRequire} = require('node:module');
const {pathToFileURL: fileUrl} = require('node:url');
const requireWeb = createRequire(path.join(__dirname, '../../web/package.json'));
const React = requireWeb('react');
const {renderToStaticMarkup} = requireWeb('react-dom/server');
const esbuild = requireWeb('esbuild');
function shellComponents() {
  const built = esbuild.buildSync({entryPoints:[path.join(__dirname,'../../web/app/AppShell.jsx')],
    bundle:true,platform:'node',format:'cjs',write:false,loader:{'.css':'empty'},external:['react','react-dom']});
  const module = {exports:{}};
  new Function('require','module','exports',built.outputFiles[0].text)(requireWeb,module,module.exports);
  return module.exports;
}
(async()=>{
  const {resolveRoute,createNativeRouter} = await import(fileUrl(path.join(__dirname,'../../web/app/router.mjs')));
  const {validateContext} = await import(fileUrl(path.join(__dirname,'../../web/app/host-client.mjs')));
  const {WorkspaceSelector} = shellComponents();
  const registry={hostKind:'scada',authKind:'sessionCookie',modules:['configuration','monitoring','pointDiagnostics'],
    workspacePaths:['/ops','/engineering','/diagnostics'],documentRoutes:['/login','/workspaces','/password','/ops','/engineering','/diagnostics']};
  const workspace=(id,name=id)=>({id,name,entryPath:`/${id}`});
  const session=(items,user={displayName:'调度员',username:'operator'})=>({csrfToken:'test-csrf',user,availableWorkspaces:items});
  const context=items=>validateContext({schemaVersion:'1',hostKind:'scada',configAuthority:'scadaProject',workspaces:items,modules:registry.modules},registry);
  const resolve=(items,path='/workspaces',selectedWorkspaceId=null,user)=>resolveRoute({registry,session:session(items,user),context:context(items),path,selectedWorkspaceId});
  const render=items=>renderToStaticMarkup(React.createElement(WorkspaceSelector,{workspaces:items,onSelect(){}}));
  for(const path of ['/workspaces','/engineering','/ops','/login']){
    const route=resolve([],path);assert.equal(route.page,'workspaces');assert.equal(route.path,'/workspaces');
  }
  const empty=render([]);assert.match(empty,/id="empty-workspaces"/);assert.match(empty,/data-count="0"/);assert.doesNotMatch(empty,/class="workspace-card/);
  for(const id of ['ops','engineering','diagnostics']){
    const only=workspace(id,`授权的${id}工作区`);
    for(const path of ['/login','/workspaces','/unknown',`/${id}`]){
      const route=resolve([only],path);assert.equal(route.page,'workspace');assert.equal(route.workspace,id);assert.equal(route.path,only.entryPath);
    }
    assert.equal(resolve([only],'/workspaces','another-workspace').workspace,id,'workspace count, not prior choice, decides a single-workspace entry');
  }
  const granted=[workspace('ops','值班运行'),workspace('engineering','工程设置'),workspace('diagnostics','通信排障')];
  for(const path of ['/login','/engineering','/diagnostics','/workspaces']){
    assert.equal(resolve(granted,path).page,'workspaces','new or restored multi-workspace sessions require an explicit session-local choice');
    assert.equal(resolve(granted,path).path,'/workspaces');
  }
  const selected=resolve(granted,'/diagnostics','diagnostics');assert.equal(selected.page,'workspace');assert.equal(selected.workspace,'diagnostics');
  assert.equal(resolve(granted,'/engineering','diagnostics').page,'workspaces','deep links cannot change the selected workspace');
  assert.equal(resolve(granted,'/workspaces','diagnostics').page,'workspaces','back to selection is explicit for multiple workspaces');
  assert.equal(resolve(granted,'/diagnostics',null).page,'workspaces','logout/login starts with no retained workspace selection');
  const navigation=render(granted);assert.match(navigation,/data-count="3"/);assert.match(navigation,/id="workspace-list"/);assert.doesNotMatch(navigation,/class="workspace-card /);
  for(const item of granted){assert.ok(navigation.includes(`href="${item.entryPath}"`));assert.ok(navigation.includes(`<span>${item.name}</span></a>`));}
  assert.match(navigation,/从导航中选择工作区/);assert.doesNotMatch(navigation,/示例工程|默认工程|在线节点|运行正常|已连接/,'workspace selection invents no engineering or runtime state');
  const escaped=render([workspace('ops','<img src=x>运行'),workspace('diagnostics','维护台')]);
  assert.ok(escaped.includes('&lt;img src=x&gt;运行'));assert.ok(!escaped.includes('<img src=x>'));
  const invalid=[null,{}, {id:'engineering',name:'bad',entryPath:'https://example.invalid/engineering'},
    {id:'engineering',name:'bad',entryPath:'//example.invalid/engineering'},
    {id:'engineering',name:'bad',entryPath:'/engineering?override=true'},
    {id:'engineering',name:'bad',entryPath:'/engineering#settings'},
    {id:'engineering',name:'bad',entryPath:'/engineering/'},
    {id:'engineering',name:'bad',entryPath:'/unknown'},
    {id:'engineering',name:'bad',entryPath:'/password'}, {id:'engineering',name:'bad',entryPath:42}];
  for(const item of invalid)assert.throws(()=>context([workspace('ops'),item]),/工作区目录/,'malformed server directories fail closed before any route is accepted');
  assert.throws(()=>context({ops:workspace('ops')}),/上下文/);
  for(const user of [{displayName:'x',roles:['a','b','c']},{displayName:'x',roles:[]},{}]){
    assert.equal(resolve([], '/engineering',null,user).page,'workspaces');
    assert.equal(resolve([workspace('ops')],'/workspaces',null,user).workspace,'ops');
    assert.equal(resolve(granted,'/engineering',null,user).page,'workspaces');
  }
  const listeners=new Map(),history=[];const browser={location:{pathname:'/engineering'},
    history:{pushState(_a,_b,path){browser.location.pathname=path;history.push(path);},replaceState(_a,_b,path){browser.location.pathname=path;history.push(path);}},
    addEventListener(type,fn){listeners.set(type,fn);},removeEventListener(type){listeners.delete(type);}};
  let locked=true,changes=[];const router=createNativeRouter({browser,canNavigate:()=>!locked,onChange:path=>changes.push(path)});
  assert.equal(router.navigate('/ops'),false);assert.equal(browser.location.pathname,'/engineering');
  browser.location.pathname='/ops';listeners.get('popstate')();assert.equal(browser.location.pathname,'/engineering');assert.equal(changes.length,0);
  locked=false;assert.equal(router.navigate('/ops'),true);assert.equal(changes.at(-1),'/ops');
  for(const path of ['https://example.invalid/engineering','//example.invalid/ops','/ops?override=true','/ops#anchor'])assert.equal(router.navigate(path),false);
  router.close();assert.equal(listeners.size,0);
  const hostSource=fs.readFileSync(path.join(__dirname,'../../web/hosts/scada/workspace.html'),'utf8');
  assert.doesNotMatch(hostSource,/id="(?:login-form|header-session|workspace-list|password-form)"/,'SCADA business templates cannot install a second account or workspace shell');
  console.log('workspace home: OK (shared React selector, zero/single/multiple routing, explicit selection, safe directories and navigation guards)');
})().catch(error=>{console.error(error);process.exitCode=1;});
