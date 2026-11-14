const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),os=require('node:os');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]})),{chromium}=require('playwright');
// Optional standalone runner. The desktop task validates this flow through CUA.
(async()=>{
 const root=path.resolve(__dirname,'../../web'),out=fs.mkdtempSync(path.join(os.tmpdir(),'shared-forwarding-'));let browser;
 try{
  await build({stdin:{contents:`import React,{useState,useRef} from 'react';import {createRoot} from 'react-dom/client';import {ForwardingEditor} from './features/forwarding/ForwardingEditor.jsx';import './app/management-theme.css';import './app/central-unified.css';import './workspaces/engineering/engineering.css';const business=new URLSearchParams(location.search).get('business');function App(){const [away,setAway]=useState(false);const pending=useRef(false),leave=useRef(null);return <div className="pc-app-shell" data-business={business}><button onClick={()=>{if(pending.current){leave.current?.(()=>setAway(true));return;}setAway(true);}}>离开测试页</button>{away?<><p>运行页</p><button onClick={()=>setAway(false)}>返回测试页</button></>:<ForwardingEditor context={{business,projectId:'p',revisionId:'draft',actorUserId:'u',csrfToken:'test',visible:true,editable:true,registerLeaveHandler:handler=>{leave.current=handler;},onPendingChange:value=>{pending.current=value;}}}/>}</div>}createRoot(document.getElementById('root')).render(<App/>);`,resolveDir:root,loader:'jsx'},bundle:true,outfile:path.join(out,'app.js'),format:'esm',logLevel:'silent',loader:{'.svg':'dataurl'}});
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
  for(const business of ['forward','auxiliary','central']){
   const page=await browser.newPage({viewport:{width:1366,height:768}}),errors=[],writes=[],reads=[];page.on('pageerror',error=>errors.push(error.message));
   let revision='3',version='0',configuration={schemaVersion:2,projectId:'p',destinations:[],mappings:[],iec104Ranges:[]},failSave=false;
   const all=Array.from({length:130},(_,i)=>({pointId:`p${String(i+1).padStart(3,'0')}`,name:`点位${i+1}`,type:'analog',unit:'℃',sourceStatus:'active',sources:[{bindingId:`b${i+1}`,channelId:'c',nodeId:'n',enabled:true,ioa:i+1,typeId:13}]})),byId=new Map(all.map(point=>[point.pointId,point]));
   await page.route('http://localhost/**',route=>{const pathname=new URL(route.request().url()).pathname;if(pathname==='/')return route.fulfill({contentType:'text/html',body:'<meta name="viewport" content="width=device-width,initial-scale=1"><link rel="stylesheet" href="/app.css"><div id="root"></div><script type="module" src="/app.js"></script>'});if(['/app.js','/app.css'].includes(pathname))return route.fulfill({contentType:pathname.endsWith('.css')?'text/css':'text/javascript',body:fs.readFileSync(path.join(out,pathname))});return route.abort();});
   await page.route('**/api/**',route=>{
    const request=route.request(),url=new URL(request.url()),common={schemaVersion:1,projectId:'p',revisionId:'draft'};
    if(url.pathname==='/api/v1/forwarding/draft'&&request.method()==='GET')return route.fulfill({json:{...common,revisionRowVersion:revision,configurationRowVersion:version,contentSha256:'a'.repeat(64),configuration}});
    if(url.pathname==='/api/v1/forwarding/draft'&&request.method()==='PUT'){
     const input=request.postDataJSON();writes.push(input);assert.equal(input.expectedRevisionRowVersion,revision);assert.equal(input.expectedConfigurationRowVersion,version);assert.equal(request.headers()['x-csrf-token'],'test');
     if(failSave)return route.fulfill({status:503,json:{message:'隔离保存结果未知'}});
     configuration=input.configuration;revision=String(BigInt(revision)+1n);version=String(BigInt(version)+1n);return route.fulfill({json:{...common,operationId:input.operationId,revisionRowVersion:revision,configurationRowVersion:version,contentSha256:'a'.repeat(64),replayed:false}});
    }
    if(url.pathname==='/api/v1/forwarding/sources'){
     const after=url.searchParams.get('afterPointId')||'',limit=Number(url.searchParams.get('limit')||64),remaining=all.filter(point=>point.pointId>after),points=remaining.slice(0,limit);reads.push(after);return route.fulfill({json:{...common,revisionRowVersion:revision,nodes:[{nodeId:'n'}],points,nextAfterPointId:remaining.length>limit?points.at(-1).pointId:''}});
    }
    if(url.pathname==='/api/v1/forwarding/sources/page'){
     const input=request.postDataJSON();let matches=(input.selectedPointIds?input.selectedPointIds.map((id,selectionIndex)=>({...byId.get(id),selectionIndex})).sort((a,b)=>a.pointId.localeCompare(b.pointId)||a.selectionIndex-b.selectionIndex):all).filter(point=>(!input.q||point.name.includes(input.q)||point.pointId.includes(input.q)||input.searchSelectionIndexes?.includes(point.selectionIndex))&&(!input.channelId||point.sources.some(source=>source.channelId===input.channelId))&&(!input.pointType||point.type===input.pointType));
     const totalPages=Math.max(1,Math.ceil(matches.length/input.pageSize)),pageNumber=input.pageNumber==='last'?totalPages:Math.min(input.pageNumber,totalPages);return route.fulfill({json:{...common,revisionRowVersion:revision,nodes:[{nodeId:'n'}],channels:[{channelId:'c',nodeId:'n',name:'测试通道'}],points:matches.slice((pageNumber-1)*input.pageSize,pageNumber*input.pageSize),nextAfterPointId:'',totalCount:matches.length,totalPages,pageNumber,pageSize:input.pageSize}});
    }
    return route.fulfill({status:404,json:{message:'夹具不提供此接口'}});
   });
   await page.goto(`http://localhost/?business=${business}`);
   await page.getByRole('button',{name:'添加转发目标',exact:true}).click();await page.getByRole('button',{name:'取消',exact:true}).click();assert.equal(await page.getByText('0 个转发目标',{exact:true}).count(),1);
   await page.getByRole('button',{name:'添加转发目标',exact:true}).click();await page.getByLabel('目标名称',{exact:true}).fill('调度中心');await page.getByLabel('监听 IP',{exact:true}).fill('0.0.0.0');await page.getByRole('button',{name:'添加',exact:true}).click();assert.equal(writes.length,0);
   await page.getByRole('button',{name:'选点',exact:true}).click();await page.getByText('第 1 / 3 页',{exact:true}).waitFor();await page.getByRole('button',{name:'末页',exact:true}).click();await page.getByText('第 3 / 3 页',{exact:true}).waitFor();await page.getByRole('button',{name:'全选当前节点采集点',exact:true}).click();await page.getByRole('tab',{name:'已选转发点 130',exact:true}).waitFor();assert.ok(reads.includes('p128'));
   await page.getByRole('tab',{name:'已选转发点 130',exact:true}).click();await page.getByLabel('搜索已选点',{exact:true}).fill('点位130');await page.getByRole('button',{name:'搜索',exact:true}).click();await page.getByRole('button',{name:'编辑 点位130 输出地址',exact:true}).waitFor();
   await page.getByRole('button',{name:'保存草稿',exact:true}).click();await page.getByRole('button',{name:'保存草稿',exact:true}).waitFor({state:'visible'});await page.waitForFunction(()=>document.querySelector('.sf-actions button:nth-last-child(2)')?.disabled);assert.equal(writes.length,1);assert.equal(configuration.mappings.length,130);
   await page.getByRole('navigation',{name:'转发配置内容'}).getByRole('button',{name:'转发配置',exact:true}).click();
   for(const [width,height] of [[1920,1080],[1366,768],[390,844]]){await page.setViewportSize({width,height});assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));}
   await page.setViewportSize({width:1366,height:768});await page.getByRole('button',{name:'编辑调度中心',exact:true}).click();await page.getByLabel('目标名称',{exact:true}).fill('放弃修改');await page.getByRole('button',{name:'确定',exact:true}).click();await page.getByRole('button',{name:'离开测试页',exact:true}).click();await page.getByRole('button',{name:'不保存，离开',exact:true}).click();await page.getByText('运行页',{exact:true}).waitFor();assert.equal(writes.length,1);
   await page.getByRole('button',{name:'返回测试页',exact:true}).click();await page.getByRole('button',{name:'编辑调度中心',exact:true}).click();await page.getByLabel('目标名称',{exact:true}).fill('结果未知');await page.getByRole('button',{name:'确定',exact:true}).click();failSave=true;await page.getByRole('button',{name:'保存草稿',exact:true}).click();await page.getByText('保存结果未知。请查询原操作，核验前不能再次保存。',{exact:true}).waitFor();assert.equal(await page.getByRole('button',{name:'保存草稿',exact:true}).isDisabled(),true);assert.equal(writes.length,2);assert.deepEqual(errors,[]);
   await page.close();console.log(`PASS ${business}: staged target, direct paging, selection, CAS, leave and unknown result`);
  }
 }finally{await browser?.close();fs.rmSync(out,{recursive:true,force:true});}
})().catch(error=>{console.error(error);process.exitCode=1;});
