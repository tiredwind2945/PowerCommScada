// Isolated browser test: all HTTP responses are controlled fixtures.
const assert=require('node:assert/strict');
const path=require('node:path');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require('playwright');
(async()=>{
  const root=path.resolve(__dirname,'../..');
  const source=`import React from 'react';import {createRoot} from 'react-dom/client';
import {HistorySelectionPage} from './features/points/HistorySelectionPage.jsx';
import {ScadaAcquisition} from './workspaces/engineering/ScadaAcquisition.jsx';
const context={projectId:'project',revisionId:'draft',actorUserId:'actor',csrfToken:'csrf',editable:true,onChanged(){}};
const direct=${process.env.HISTORY_STANDALONE==='1'};
createRoot(document.getElementById('root')).render(direct?<ScadaAcquisition context={{point:{...context,business:'central'},channel:context,binding:context,historyVisible:true,onPendingChange(){}}}/>:<HistorySelectionPage context={context} onBack={()=>{}} onPendingChange={()=>{}}/>);`;
  const bundled=await build({stdin:{contents:source,resolveDir:path.join(root,'web'),sourcefile:'fixture.jsx',loader:'jsx'},bundle:true,platform:'browser',format:'iife',write:false,logLevel:'silent',loader:{'.css':'empty','.svg':'dataurl','.png':'dataurl'},define:{'process.env.NODE_ENV':'"production"'}});
  const policy={schemaVersion:1,onValueChange:true,onQualityChange:true,periodicMillis:120000,maximumGapMillis:null,floatDeadband:0,inputSource:'realtime'};
  const points=[{pointId:'a',name:'电压',type:'analog',unit:'V',rowVersion:'1',iec104Inputs:[],historyPolicy:null},
    {pointId:'b',name:'遥信',type:'single_point',unit:'',rowVersion:'1',iec104Inputs:[],historyPolicy:null},
    {pointId:'c',name:'已选点',type:'single_point',unit:'',rowVersion:'1',iec104Inputs:[],historyPolicy:policy}];
  for(let i=0;i<48;i++)points.push({pointId:`d${String(i).padStart(2,'0')}`,name:`备用${i}`,type:'single_point',unit:'',rowVersion:'1',iec104Inputs:[],historyPolicy:null});
  const atCapacity=process.env.HISTORY_50K==='1';
  if(atCapacity)for(let i=0;i<49999;i++)points.push({pointId:`load-${String(i).padStart(5,'0')}`,name:`合成点 ${i}`,
    type:'single_point',unit:'',rowVersion:'1',iec104Inputs:[],historyPolicy:policy});
  let revision=4, writes=0, receipt=null, failAfterCommit=false;
  const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome',args:['--no-sandbox']});
  try{
    const page=await browser.newPage(),errors=[];page.on('pageerror',error=>errors.push(error.message));
    await page.route('http://localhost/**',async route=>{
      const request=route.request(),url=new URL(request.url());
      if(url.pathname==='/')return route.fulfill({contentType:'text/html',body:'<div id="root"></div><script src="/app.js"></script>'});
      if(url.pathname==='/app.js')return route.fulfill({contentType:'text/javascript',body:bundled.outputFiles[0].text});
      if(url.pathname==='/api/v1/screens/draft')return route.fulfill({json:{schemaVersion:1,projectId:'project',revisionId:'draft',revisionRowVersion:String(revision),screens:[{screenId:'main',name:'主接线图',rowVersion:'1'}]}});
      if(url.pathname==='/api/v1/draft-points/list'){
        const text=(url.searchParams.get('text')||'').toLowerCase(),after=url.searchParams.get('afterPointId')||'';
        const filtered=points.filter(p=>p.pointId>after&&(!text||p.name.toLowerCase().includes(text)||p.pointId.includes(text))),visible=filtered.slice(0,50);
        return route.fulfill({json:{schemaVersion:'1',projectId:'project',revisionId:'draft',revisionRowVersion:String(revision),points:visible,nextAfterPointId:filtered.length>50?visible.at(-1).pointId:null}});
      }
      if(url.pathname==='/api/v1/history/selection'&&request.method()==='GET')return route.fulfill({json:{schemaVersion:1,projectId:'project',revisionId:'draft',revisionRowVersion:String(revision),
        selected:points.filter(p=>p.historyPolicy).map(p=>({pointId:p.pointId,name:p.name,type:p.type,historyPolicy:p.historyPolicy,screenIds:['a','b'].includes(p.pointId)?['main']:[]})),
        screenReferences:[{pointId:'a',type:'analog',screenIds:['main']},{pointId:'b',type:'single_point',screenIds:['main']}]}});
      if(url.pathname==='/api/v1/history/selection'&&request.method()==='PUT'){
        const body=request.postDataJSON();assert.equal(body.expectedRevisionRowVersion,String(revision));writes++;
        for(const change of body.changes)points.find(p=>p.pointId===change.pointId).historyPolicy=change.historyPolicy;
        receipt={schemaVersion:'1',projectId:'project',revisionId:'draft',operationId:body.operationId,action:'historySelect',revisionRowVersion:String(++revision),requestSha256:'a'.repeat(64),setupRowVersion:'1',replayed:true};
        if(failAfterCommit)return route.fulfill({status:503,json:{message:'结果未知'}});
        return route.fulfill({json:{...receipt,schemaVersion:1,replayed:false}});
      }
      if(url.pathname==='/api/v1/engineering/operation')return route.fulfill({json:receipt});
      return route.fulfill({status:404,json:{message:'unexpected fixture request'}});
    });
    await page.goto('http://localhost/');
    if(atCapacity){
      await page.getByText('已选择 50000 / 50000 个点',{exact:false}).waitFor();
      await page.getByText('查看已选择点（50000）',{exact:true}).click();
      await page.getByText('第 1 / 500 页',{exact:true}).waitFor();
      assert.equal(await page.getByRole('button',{name:'移除',exact:true}).count(),100);
      await page.locator('details').getByRole('button',{name:'下一页',exact:true}).click();
      await page.getByText('第 2 / 500 页',{exact:true}).waitFor();
      assert.equal(await page.getByRole('button',{name:'移除',exact:true}).count(),100);
      await page.getByRole('checkbox',{name:'留史 电压'}).click();
      await page.getByText(/最多 50000 个，请先移除其他点/).waitFor();
      assert.equal(writes,0);
      assert.deepEqual(errors,[]);
      console.log('PASS 50000 selected points, bounded rendering and over-limit edit rejection');
      return;
    }
    if(process.env.HISTORY_STANDALONE==='1'){
      await page.getByRole('heading',{name:'历史数据'}).waitFor();
      assert.equal(await page.getByRole('button',{name:'返回点表'}).count(),0);
      assert.equal(await page.getByText('点位维护',{exact:false}).count(),0);
    }
    await page.getByText('已选择 1 / 50000 个点',{exact:false}).waitFor();
    assert.equal(await page.getByLabel('留史 电压').isChecked(),false);
    await page.getByLabel('画面或接线图').selectOption('main');
    await page.getByRole('button',{name:'添加该画面的全部点'}).click();
    assert.equal(await page.getByLabel('留史 电压').isChecked(),true);
    assert.equal(await page.getByLabel('留史 遥信').isChecked(),true);
    await page.getByRole('button',{name:'下一页'}).click();
    await page.getByLabel('留史 备用47').check();
    await page.getByRole('button',{name:'返回第一页'}).click();
    assert.equal(await page.getByLabel('留史 电压').isChecked(),true);
    await page.getByRole('button',{name:/保存留史选择/}).click();
    await page.getByText('已选择 4 / 50000 个点',{exact:false}).waitFor();
    assert.equal(writes,1);assert.equal(points[0].historyPolicy.periodicMillis,60000);assert.equal(points[2].historyPolicy.periodicMillis,120000);
    failAfterCommit=true;
    await page.getByLabel('留史 遥信').uncheck();
    await page.getByRole('button',{name:/保存留史选择/}).click();
    await page.getByRole('button',{name:'按原操作号核查'}).waitFor();
    await page.reload();await page.getByRole('button',{name:'按原操作号核查'}).waitFor();
    await page.getByRole('button',{name:'按原操作号核查'}).click();
    await page.getByText('已选择 3 / 50000 个点',{exact:false}).waitFor();
    assert.equal(writes,2);assert.deepEqual(errors,[]);
    console.log('PASS history selection screen shortcut, atomic save, reload and receipt recovery');
  }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
