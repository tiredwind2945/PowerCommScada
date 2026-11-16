#!/usr/bin/env node
// Verify that adopting an already-authorized project does not restart the workspace.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const http = require('node:http');
const os = require('node:os');
const {build} = require(require.resolve('esbuild', {paths: [path.resolve(__dirname, '../../web')]}));
const {chromium} = require('playwright');
const root = path.resolve(__dirname, '../..');
(async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'project-adoption-'));
  let server, browser;
  try {
    fs.writeFileSync(path.join(dir, 'entry.jsx'), `
import React from ${JSON.stringify(path.join(root, 'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root, 'web/node_modules/react-dom/client.js'))};
import {useCurrentProject} from ${JSON.stringify(path.join(root, 'web/features/project/CurrentProject.jsx'))};
function Content({project}) {React.useEffect(()=>{window.mounts++;return()=>window.unmounts++;},[]);return <p>项目 {project.projectId}</p>;}
function App() {
 const [projectId,setProjectId]=React.useState(''), [epoch,setEpoch]=React.useState(1);
 const state=useCurrentProject({projectId,epoch});
 React.useEffect(()=>{if(state.project&&!projectId)setProjectId(state.project.projectId);},[state.project,projectId]);
 return <><button onClick={()=>setProjectId('q')}>切换工程</button><button onClick={()=>setEpoch(value=>value+1)}>更新授权</button>{state.loading?<p>加载中</p>:state.error?<p role="alert">{state.error}</p>:state.project?<Content project={state.project}/>:null}</>;
}
window.mounts=0;window.unmounts=0;createRoot(document.getElementById('root')).render(<App/>);
`);
    await build({entryPoints:[path.join(dir,'entry.jsx')],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',logLevel:'silent'});
    server=http.createServer((req,res)=>{if(req.url==='/app.js'){res.setHeader('content-type','application/javascript');res.end(fs.readFileSync(path.join(dir,'app.js')));}else res.end('<div id="root"></div><script src="/app.js"></script>');});
    await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
    browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
    const page=await browser.newPage();let reads=0, nextProject='p', denied=false;
    await page.route('**/api/v1/projects?*',route=>{
      reads++;
      if(denied)return route.fulfill({status:500,json:{message:'授权核验失败'}});
      return route.fulfill({json:{schemaVersion:'1',projects:[{projectId:nextProject,name:'工程',status:'active',activeRevisionId:'r'}],nextAfterProjectId:null}});
    });
    await page.goto(`http://127.0.0.1:${server.address().port}/`);
    await page.getByText('项目 p').waitFor();
    await page.waitForFunction(()=>window.mounts===1);
    await page.waitForTimeout(150);
    assert.equal(reads,1,'adopting the initial verified project must not repeat verification');
    assert.deepEqual(await page.evaluate(()=>[window.mounts,window.unmounts]),[1,0],'adoption must retain the mounted workspace');
    nextProject='q';await page.getByText('切换工程').click();await page.getByText('项目 q').waitFor();
    assert.equal(reads,2,'switching projects must verify the new project');
    denied=true;await page.getByText('更新授权').click();await page.getByRole('alert').waitFor();
    assert.equal(reads,3,'an authorization epoch change must trigger verification');
    assert.equal(await page.getByText('项目 q').count(),0,'a failed authorization check must not retain project content');
    console.log('PASS initial project adoption preserves workspace; project and authorization changes reverify');
  } finally {await browser?.close();if(server?.listening)await new Promise(resolve=>server.close(resolve));fs.rmSync(dir,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
