// Exercise the public channel dialog in the three business workspaces.
const assert=require('node:assert/strict');
const fs=require('node:fs'), path=require('node:path'), os=require('node:os'), http=require('node:http');
const root=path.resolve(__dirname,'../..');
const {build}=require(require.resolve('esbuild',{paths:[path.join(root,'web')]}));
const {chromium}=require('playwright');

async function main(){
  const dir=fs.mkdtempSync(path.join(os.tmpdir(),'scl-channel-dialog-'));
  let browser,server;
  try{
    const entry=path.join(dir,'entry.jsx');
    fs.writeFileSync(entry,`import React from ${JSON.stringify(path.join(root,'web/node_modules/react/index.js'))};
import {createRoot} from ${JSON.stringify(path.join(root,'web/node_modules/react-dom/client.js'))};
import {ProjectSetup} from ${JSON.stringify(path.join(root,'web/workspaces/engineering/ProjectSetup.jsx'))};
import {Iec104ChannelSelection} from ${JSON.stringify(path.join(root,'web/features/forwarding/Iec104ChannelSelection.jsx'))};
import {applyIec104ChannelBatch} from ${JSON.stringify(path.join(root,'web/features/forwarding/select-points.mjs'))};
const selected={destinationId:'upstream',nodeId:'node',protocol:'iec104Server'};
const sources=[{id:'mms-yx',name:'MMS 单点',type:'single_point',sourceStatus:'active',sourceOrder:1,sourceSheet:'SCL',sourceSheetOrder:1,
  inputs:[{protocol:'iec61850',mmsType:'single_point',reference:'LD0/LLN0$ST$Mod$stVal',enabled:true,nodeId:'node',channelId:'mms'}]}];
const client={sourcePage:async()=>({revisionRowVersion:'1',pageNumber:1,totalCount:1,totalPages:1,points:sources})};
function Batch(){return <Iec104ChannelSelection selected={selected} mappings={[]} ranges={[]} channels={[{channelId:'mms',name:'MMS 采集通道',nodeId:'node'}]} client={client}
  page={{revisionRowVersion:'1'}} editable onApply={options=>{window.fixtureMappings=applyIec104ChannelBatch({destinations:[selected],mappings:[],iec104Ranges:[]},selected.destinationId,options).configuration.mappings;return '';}}/>;}
createRoot(document.getElementById('root')).render(location.search==='?mms-batch'?<Batch/>:<ProjectSetup context={{business:location.search.slice(1),localForward:location.search==='?forward',visible:true,project:{projectId:'project',name:'测试工程',status:'pending_activation',rowVersion:'1'},revisionId:'draft',actorUserId:'tester',epoch:1,csrfToken:'test'}}/>);`);
    await build({entryPoints:[entry],bundle:true,outfile:path.join(dir,'app.js'),format:'iife',platform:'browser',define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},loader:{'.css':'empty','.svg':'text','.html':'text','.png':'dataurl'},logLevel:'silent'});
    server=http.createServer((req,res)=>{res.setHeader('Content-Type',req.url==='/app.js'?'application/javascript':'text/html; charset=utf-8');if(req.url==='/app.js')res.end(fs.readFileSync(path.join(dir,'app.js')));else res.end('<meta charset="utf-8"><div id="root"></div><script src="/app.js"></script>');});
    await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
    browser=await chromium.launch({executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome',headless:true});
    for(const business of ['forward','auxiliary','central']){
      const page=await browser.newPage({viewport:{width:1440,height:900}});page.setDefaultTimeout(7000);
      const errors=[];page.on('pageerror',e=>errors.push(e.message));
      const devices=[{ied:'IED',accessPoint:'S1'}];
      if(business==='central') devices.push({ied:'IED2',accessPoint:'S2'});
      const instances=business==='forward'?1:2;
      const common={schemaVersion:'1',projectId:'project'};
      const key='IEDLD/LLN0$ST$Switch$stVal',report='IEDLD/LLN0$BR$changes';
      await page.route('**/api/**',async route=>{
        const req=route.request(),url=new URL(req.url());
        const send=body=>route.fulfill({json:{...common,...body}});
        if(business==='forward'&&url.pathname.includes('/forward-local/v1/')){
          const respond=body=>route.fulfill({json:{schemaVersion:1,ok:true,instanceId:'e2e-local',...body}});
          if(url.pathname.endsWith('/directory'))return respond({generation:'1',sha256:'a'.repeat(64),configuration:{schemaVersion:1,channels:[],destinations:[],pointCounts:{},mappingCounts:{}}});
          if(url.pathname.endsWith('/configuration'))return respond({generation:'1',sha256:'a'.repeat(64),configuration:{schemaVersion:1,channels:[],points:[],destinations:[],mappings:[]}});
          if(url.pathname.endsWith('/drafts'))return respond({drafts:[]});
          if(url.pathname.endsWith('/status'))return respond({generation:'1',runtimeState:'stopped'});
          if(url.pathname.endsWith('/iec61850/model')){
            const v=req.postDataJSON(), commonPage={sha256:v.resource.sha256,ied:v.ied,accessPoint:v.accessPoint,offset:0};
            return respond({catalog:v.ied?{...commonPage,total:1,reports:[{key:report,dataset:'changes',buffered:true,indexed:true,instances}],points:[{key,name:'开关位置',reference:key,type:'double_point',reports:[report]}]}:{...commonPage,total:devices.length,devices}});
          }
        }
        if(url.pathname.endsWith('/engineering/setup')&&req.method()==='GET')return send({revisionId:'draft',revisionRowVersion:'1',setupRowVersion:'1',nodeIds:['node'],setup:{schemaVersion:1,projectId:'project',scheme:business,sources:[],drawings:[],resolutions:{}},pointCount:0,channelCount:0});
        if(url.pathname.endsWith('/scl-upload')){const v=req.postDataJSON();return send({uploadId:v.uploadId,fileId:v.fileId,sha256:v.sha256,nextOffset:v.totalBytes,complete:true});}
        if(url.pathname.endsWith('/scl-catalog')){
          const v=req.postDataJSON();const commonPage={sha256:v.sha256,ied:v.ied,accessPoint:v.accessPoint,offset:0};
          return send(v.ied?{...commonPage,total:1,reports:[{key:report,dataset:'changes',buffered:true,indexed:true,instances}],points:[{key,name:'开关位置',reference:key,type:'double_point',reports:[report]}]}:{...commonPage,total:devices.length,devices});
        }
        return route.fulfill({status:404,json:{code:'NOT_FOUND'}});
      });
      await page.goto('http://127.0.0.1:'+server.address().port+'/?'+business);
      await page.getByRole('button',{name:'添加采集通道',exact:true}).click().catch(async e=>{console.error(business,errors,(await page.locator('body').innerText()).slice(0,800));throw e;});
      const dialog=page.getByRole('dialog');
      await dialog.getByLabel('采集协议').selectOption('iec61850');
      const advanced=dialog.locator('summary').filter({hasText:'高级设置'});
      assert.equal(await dialog.getByLabel('通道名称').isVisible(),false);
      assert.equal(await dialog.getByLabel('MMS 端口').isVisible(),false);
      await dialog.getByLabel('装置 IP 地址').fill('127.0.0.1');
      await dialog.locator('input[type=file]').setInputFiles(path.join(root,'tests/forward/data/iec61850_minimal.scd'));
      if(devices.length>1) await dialog.getByLabel('IED / 接入点').selectOption(JSON.stringify(['IED','S1']));
      else await dialog.getByText('IED / 接入点 · IED / S1').waitFor();
      await dialog.getByLabel('报告控制块').selectOption(report);
      await dialog.getByLabel('订阅此报告').check();
      const instance=dialog.getByLabel(/分配给本客户端的报告实例/);
      if(instances>1) await instance.selectOption('2');
      else {
        assert.equal(await instance.isVisible(),false);
        await advanced.click();
        await instance.selectOption('1');
        await advanced.click();
      }
      await dialog.getByRole('button',{name:'选择本页有报告覆盖的点'}).click();
      await dialog.getByText('已选 1 个报告 · 1 个点').waitFor();
      await dialog.getByRole('button',{name:'添加',exact:true}).click();
      await page.getByText('IEC 61850 MMS',{exact:true}).waitFor();
      await page.getByRole('button',{name:'编辑IED',exact:true}).click();
      await advanced.click();
      const port=dialog.getByLabel('MMS 端口');
      assert.equal(await port.inputValue(),'102');
      await port.fill('65536');
      await advanced.click();
      await dialog.getByRole('button',{name:'确定',exact:true}).click();
      await dialog.getByText('MMS 端口须为 1 到 65535 的整数。').waitFor();
      assert.equal(await port.isVisible(),true);
      await port.fill('8102');
      await dialog.getByLabel('通道名称').fill('主变采集');
      await dialog.getByRole('button',{name:'确定',exact:true}).click();
      await page.getByRole('button',{name:'编辑主变采集',exact:true}).click();
      assert.equal(await port.isVisible(),false);
      await dialog.getByLabel('报告控制块').selectOption(report);
      await advanced.click();
      assert.equal(await instance.inputValue(),String(instances));
      assert.equal(await port.inputValue(),'8102');
      await port.fill('9000');
      await dialog.getByRole('button',{name:'取消',exact:true}).click();
      await page.getByText(/端口 8102/).waitFor();
      assert.deepEqual(errors,[]);await page.close();console.log('PASS '+business+' MMS channel editor');
    }
    const forwarding=await browser.newPage({viewport:{width:1440,height:900}});
    await forwarding.goto('http://127.0.0.1:'+server.address().port+'/?mms-batch');
    await forwarding.getByRole('checkbox',{name:'MMS 采集通道'}).check();
    await forwarding.getByRole('button',{name:'生成编号预览'}).click();
    await forwarding.getByText('新增 1 点，已加入 0 点，不可转发 0 点').waitFor();
    await forwarding.getByRole('button',{name:'应用到转发点表'}).click();
    assert.deepEqual(await forwarding.evaluate(()=>window.fixtureMappings.map(row=>[row.sourcePointId,row.iec104Address.ioa,row.iec104Address.typeId])),[['mms-yx',1,1]]);
    await forwarding.close();console.log('PASS MMS source in shared IEC 104 forwarding selection');
  } finally {if(browser)await browser.close();if(server)await new Promise(r=>server.close(r));fs.rmSync(dir,{recursive:true,force:true});}
}
main().catch(e=>{console.error(e);process.exitCode=1;});
