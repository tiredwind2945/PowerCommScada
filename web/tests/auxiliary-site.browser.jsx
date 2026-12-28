import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {sha256} from '@noble/hashes/sha256';
import {bytesToHex} from '@noble/hashes/utils';
import '../app/AppShell.jsx';
import '../workspaces/engineering/engineering.css';
import '../workspaces/engineering/auxiliary-equipment-workspace.css';

const projectId='isolated-site',csrfToken='fixture-only';
const directory={schemaVersion:1,projectId,areas:[],
  stations:[{stationId:'north',name:'北站'},{stationId:'south',name:'南站'}],
  equipment:[1,2].map(i=>({equipmentId:'pump-'+i,stationId:'north',name:i+' 号排水泵',code:'P-0'+i}))};
const draft={revisionId:'draft',revisionRowVersion:'10',setupRowVersion:'2',models:{}};
const published={revisionId:'published',revisionRowVersion:'9',setupRowVersion:'1',models:{}};
const receipts=new Map(),uploads=new Map(),blobs=new Map();
const fixture=window.fixture={draft,published,directory,reads:0,writes:0,lookups:0,calls:[],pending:false,saved:null,mode:'',
  chunks:[],downloads:[]};
const api='/api/v1/auxiliary/site-models/';
const nativeFetch=globalThis.fetch;
const digest=bytes=>bytesToHex(sha256(new Uint8Array(bytes)));
const reply=(body,status=200)=>Response.json(body,{status});
const error=(status,message)=>reply({message},status);
const increment=value=>String(BigInt(value)+1n);
const assets=model=>model?[model,...(model.zones||[])].flatMap(scene=>scene.far?[scene,scene.far]:[scene]):[];
const MiB=1024*1024;

async function upload(request,query){
  const stationId=query.get('stationId');
  if(query.get('revisionId')!==draft.revisionId||!directory.stations.some(s=>s.stationId===stationId))
    return error(409,'上传目标已变化。');
  const body=await request.json();
  const {uploadId,fileId,sha256:hash,totalBytes,offset,contentBase64}=body;
  if(body.schemaVersion!=='1'||body.projectId!==projectId||!uploadId||fileId!==hash
    ||!Number.isInteger(totalBytes)||totalBytes<1||totalBytes>100*MiB||!Number.isInteger(offset)||offset<0||offset>=totalBytes)
    return error(400,'上传参数无效。');
  const binary=atob(contentBase64);
  if(binary.length!==Math.min(MiB,totalBytes-offset))return error(400,'分块大小不匹配。');
  if(!uploads.has(uploadId)&&offset===0)uploads.set(uploadId,{stationId,hash,bytes:new Uint8Array(totalBytes),next:0});
  const current=uploads.get(uploadId);
  if(!current||current.hash!==hash||current.stationId!==stationId||current.bytes.length!==totalBytes
    ||offset>current.next||offset%MiB!==0)return error(409,'上传范围或偏移量错误。');
  const nextOffset=offset+binary.length;
  for(let i=0;i<binary.length;i++){
    if(offset<current.next&&current.bytes[offset+i]!==binary.charCodeAt(i))return error(409,'重传文件不一致。');
    current.bytes[offset+i]=binary.charCodeAt(i);
  }
  current.next=Math.max(current.next,nextOffset);
  const complete=nextOffset===totalBytes;
  fixture.chunks.push({stationId,uploadId,hash,offset,nextOffset,complete});
  if(complete){
    if(digest(current.bytes.buffer)!==hash)return error(400,'文件摘要不匹配。');
    try{validateSiteGlb(current.bytes.buffer);}catch(reason){return error(400,reason.message);}
    current.complete=true;
  }
  return reply({schemaVersion:'1',projectId,uploadId,fileId,sha256:hash,nextOffset,complete,activeRevisionChanged:false});
}

// Install before evaluating the API client, including clients that capture
// fetch during module initialisation. Nothing may write outside this page.
globalThis.fetch=async(input,init={})=>{
  const request=new Request(input,init),url=new URL(request.url),{method,signal}=request;
  signal.throwIfAborted();
  if(url.origin!==location.origin)return error(403,'隔离夹具禁止跨域请求。');
  if(!url.pathname.startsWith('/api/')){
    if(method==='GET'&&/\.(?:svg|png|webp|glb|woff2?|js|mjs|jsx|css)$/.test(url.pathname))return nativeFetch(request);
    return error(403,'隔离夹具仅允许读取静态文件。');
  }
  fixture.calls.push({method,path:url.pathname,query:Object.fromEntries(url.searchParams)});
  const param=key=>url.searchParams.get(key);
  if(!url.pathname.startsWith(api)||param('projectId')!==projectId)return error(404,'未装配此接口。');
  if(fixture.mode==='denied')return error(403,'已撤销本站访问权限。');
  const action=url.pathname.slice(api.length);
  if(method!=='GET'&&request.headers.get('X-CSRF-Token')!==csrfToken)return error(403,'保存令牌无效。');
  if(method==='POST'&&action==='upload')return upload(request,url.searchParams);
  if(method==='GET'&&action==='operation'){
    fixture.lookups++;
    if(fixture.mode==='unknown')return error(503,'暂时无法查询保存凭证。');
    const entry=receipts.get(param('operationId'));
    return entry?reply({...entry,replayed:true}):error(404,'尚无此操作凭证。');
  }
  if(!['published','draft'].includes(action))return error(404,'路径无效。');
  const page=action==='draft'?draft:published;
  const common=()=>({schemaVersion:'1',projectId,revisionId:page.revisionId,
    revisionRowVersion:page.revisionRowVersion,setupRowVersion:page.setupRowVersion});
  if(method==='GET'){
    fixture.reads++;
    const stationId=param('stationId');
    if(param('revisionId')!==page.revisionId)return error(409,'修订已变化。');
    if(!directory.stations.some(s=>s.stationId===stationId))return error(400,'未知站点。');
    const model=page.models[stationId]??null;
    if(param('view')==='manifest')return reply({...common(),stationId,model});
    const hash=param('sha256');
    if(fixture.mode==='asset-denied')return error(403,'模型下载权限已撤销。');
    if(param('setupRowVersion')!==page.setupRowVersion||!assets(model).some(asset=>asset.sha256===hash))
      return error(409,'文件不在当前版本的站点清单中。');
    const bytes=blobs.get(hash);
    fixture.downloads.push({stationId,hash,action});
    return new Response(bytes,{headers:{'Content-Type':'model/gltf-binary','Content-Length':String(bytes.byteLength)}});
  }
  if(method!=='PUT'||action!=='draft')return error(405,'仅允许写入隔离草稿。');
  const raw=await request.text(),body=JSON.parse(raw),{stationId,operationId,model}=body;
  signal.throwIfAborted();
  if(body.schemaVersion!=='1'||body.projectId!==projectId||body.revisionId!==draft.revisionId||!operationId
    ||!directory.stations.some(s=>s.stationId===stationId))return error(400,'保存范围错误。');
  const requestSha256=digest(new TextEncoder().encode(raw));
  const existing=receipts.get(operationId);
  if(existing)return existing.requestSha256===requestSha256?reply({...existing,replayed:true}):error(409,'操作标识已占用。');
  if(fixture.mode==='conflict'||body.expectedRevisionRowVersion!==draft.revisionRowVersion
    ||body.expectedSetupRowVersion!==draft.setupRowVersion)return error(409,'资料版本冲突。');
  if(model!==null){
    const previous=assets(draft.models[stationId]),files=new Map();
    for(const item of assets(model)){
      const {sha256:hash,bytes,uploadId}=item;
      if(uploadId){
        const record=uploads.get(uploadId);
        if(!record?.complete||record.hash!==hash||record.stationId!==stationId||record.bytes.length!==bytes)
          return error(409,'上传文件与清单不匹配。');
        files.set(hash,record.bytes.buffer);
        delete item.uploadId;
      }else if(!previous.some(asset=>asset.sha256===hash&&asset.bytes===bytes))return error(409,'本站没有可复用的文件。');
    }
    if(model?.stationId!==stationId||siteError(model)
      ||model.anchors.some(a=>!directory.equipment.some(d=>d.stationId===stationId&&d.equipmentId===a.equipmentId)))
      return error(400,'现场模型或设备锚点无效。');
    const total=Object.values({...draft.models,[stationId]:model}).reduce((sum,item)=>sum+siteSize(item),0);
    if(total>128*MiB)return error(400,'现场模型合计超过 128 MiB。');
    for(const [hash,bytes] of files)blobs.set(hash,bytes);
    draft.models[stationId]=model;
  }else delete draft.models[stationId];
  uploads.clear();
  const retained=new Set([...Object.values(draft.models),...Object.values(published.models)].flatMap(assets).map(item=>item.sha256));
  for(const hash of blobs.keys())if(!retained.has(hash))blobs.delete(hash);
  draft.revisionRowVersion=increment(draft.revisionRowVersion);
  draft.setupRowVersion=increment(draft.setupRowVersion);
  fixture.saved=model;fixture.writes++;
  const receipt={...common(),operationId,action:'save',requestSha256,replayed:false,activeRevisionChanged:false};
  receipts.set(operationId,receipt);
  if(fixture.mode==='lost'||fixture.mode==='unknown'){
    if(fixture.mode==='lost')fixture.mode='';
    return error(503,'隔离模拟保存回执丢失。');
  }
  return reply(receipt);
};

const [{SiteModelDialog},{siteError,siteSize},{validateSiteGlb}]=await Promise.all([
  import('../features/auxiliary/spatial/SiteModelDialog.jsx'),
  import('../features/auxiliary/spatial/site-model.mjs'),
  import('../features/auxiliary/spatial/site-glb.mjs')
]);
function Fixture(){
  const [view,setView]=useState('draft');
  const readOnly=view==='published',page=readOnly?published:draft;
  const close=()=>setView('');
  function publish(){
    Object.assign(published,structuredClone(draft),{revisionId:'published'});
    setView('published');
  }
  return <div className="pc-app-shell" data-business="auxiliary">
    <section className="ae-workspace">
      <div className="site-fixture">
        <strong>现场模型 · 隔离测试</strong>
        <button onClick={()=>setView('draft')}>编辑草稿</button>
        <button onClick={publish}>模拟发布并查看</button>
        <button onClick={()=>setView('published')}>查看已发布</button>
        <output>草稿版本 {draft.revisionRowVersion} · 保存 {fixture.writes} 次</output>
      </div>
      {view&&<SiteModelDialog key={view} context={{projectId,revisionId:page.revisionId,csrfToken,readOnly,visible:true,business:'auxiliary'}}
        directory={directory} initialDevice={directory.equipment[0]} editable={!readOnly} revisionRowVersion={page.revisionRowVersion}
        onClose={close} onSaved={close} onPendingChange={value=>{fixture.pending=value;}}/>}
    </section>
  </div>;
}
const root=createRoot(document.getElementById('root'));
root.render(<Fixture/>);
if(import.meta.hot)import.meta.hot.dispose(()=>{root.unmount();globalThis.fetch=nativeFetch;});
