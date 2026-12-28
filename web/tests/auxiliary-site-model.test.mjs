import test from 'node:test';
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {importSite,siteBytes,siteCoordinates,siteError,siteSize,readSite,saveSite} from '../features/auxiliary/spatial/site-model.mjs';
import {siteProjection} from '../features/auxiliary/spatial/live.mjs';

const c={origin:[3,1,2],axis:[3,8,-8],east:10,north:-50,height:3,distance:20,bearing:0};
const local={projectId:'project',stationId:'north',revisionId:'draft'};
const versions={revisionRowVersion:'9007199254740993',setupRowVersion:'42'};
const MiB=1024*1024;
const sample=()=>readFile(new URL('../features/auxiliary/spatial/water/Scene.glb',import.meta.url));
const asset=(n,bytes=1024)=>({sha256:n.toString(16).padStart(64,'0'),bytes});
const manifest=()=>({schemaVersion:1,stationId:local.stationId,name:'主站',calibration:c,anchors:[],
  ...asset(1),far:asset(2),zones:[{id:'zone-1',name:'泵房',...asset(3),far:asset(4)}]});
const page=model=>({schemaVersion:'1',...local,...versions,model});
const after={revisionRowVersion:'9007199254740994',setupRowVersion:'43'};
const receipt=operationId=>({...after,projectId:local.projectId,revisionId:local.revisionId,
  schemaVersion:'1',operationId,action:'save',activeRevisionChanged:false,requestSha256:'a'.repeat(64),replayed:false});
const requestUrl=input=>new URL(input,'http://localhost');
const binary=bytes=>new Response(bytes,{headers:{'Content-Type':'model/gltf-binary','Content-Length':String(bytes.length)}});
function close(actual,expected){
  assert.ok(actual.every((v,i)=>Math.abs(v-expected[i])<1e-8));
}
test('control points define horizontal scale, north bearing and vertical datum independently of reference height',()=>{
  close(siteCoordinates(c,c.origin),[10,-50,3]);
  close(siteCoordinates(c,c.axis),[10,-30,17]);
  close(siteCoordinates(c,[7,0,-1]),[18,-44,1]);
  close(siteCoordinates({...c,bearing:90},[7,0,-1]),[16,-58,1]);
  close(siteCoordinates({...c,axis:[13,1,2],bearing:90},[7,0,-1]),[18,-44,1]);
  for(const change of [{distance:0},{bearing:360},{distance:Infinity},{axis:[3,12,2]},{north:null},{origin:null}])
    assert.equal(siteCoordinates({...c,...change},[0,0,0]),null);
});
test('import binds bytes and SHA, has no implicit calibration, rejects invalid pins and oversized files',async()=>{
  const data=await sample();
  const file=new File([data],'泵房.glb');
  const model=await importSite(file,'north');
  assert.equal(model.name,'泵房');
  assert.equal(model.bytes,data.length);
  assert.equal(model.file,file);
  assert.equal(model.sha256,createHash('sha256').update(data).digest('hex'));
  assert.equal(Object.hasOwn(model,'glbBase64'),false);
  assert.deepEqual(Buffer.from(await siteBytes(model,{})),data);
  await assert.rejects(siteBytes({...model,sha256:'f'.repeat(64)},{}),/摘要/);
  assert.ok(siteError(model));
  model.calibration=c;
  assert.equal(siteError(model),'');
  const pin={equipmentId:'e',point:[0,0,0]};
  assert.match(siteError({...model,anchors:[pin,pin]}),/重复/);
  assert.ok(siteError({...model,anchors:[{...pin,point:[NaN,1,2]}]}));
  await assert.rejects(importSite({name:'x.glb',size:100*MiB+1},'north'),/100 MiB/);
  await assert.rejects(importSite({name:'x.gltf',size:56},'north'),/GLB/);
});
test('site size includes all levels; file, total and zone identity limits are independent',()=>{
  const model=manifest();
  assert.equal(siteError(model),'');
  assert.equal(siteSize(model),4096);
  const full={...model,bytes:100*MiB,far:asset(2,28*MiB-2048)};
  assert.equal(siteSize(full),128*MiB);
  assert.equal(siteError(full),'');
  assert.ok(siteError({...full,far:asset(2,28*MiB-2048+1)}));
  assert.ok(siteError({...model,bytes:100*MiB+1}));
  assert.ok(siteError({...model,far:asset(2,0)}));
  const zones=Array.from({length:12},(_,i)=>({id:'zone-'+i,name:'分区'+i,...asset(20+i)}));
  assert.equal(siteError({...model,zones}),'');
  assert.ok(siteError({...model,zones:[...zones,{id:'extra',name:'第十三分区',...asset(32)}]}));
  assert.ok(siteError({...model,zones:[zones[0],{...zones[1],id:zones[0].id}]}));
  assert.ok(siteError({...model,zones:[{...zones[0],far:{sha256:'invalid',bytes:1024}}]}));
});
test('read fetches metadata only and resolves a single selected level from the same published station and version',async t=>{
  const data=await sample(),model=manifest(),urls=[];
  const sha256=createHash('sha256').update(data).digest('hex');
  model.zones[0].far={sha256,bytes:data.length};
  t.mock.method(globalThis,'fetch',async input=>{
    const url=requestUrl(input);urls.push(url);
    return url.searchParams.has('sha256')?binary(data):Response.json(page(model));
  });
  const result=await readSite({...local,published:true});
  assert.equal(urls.length,1);
  assert.deepEqual(Object.fromEntries(urls[0].searchParams),{...local,view:'manifest'});
  // Editing a name in React copies the descriptor. It must retain the read scope.
  assert.deepEqual(Buffer.from(await siteBytes({...result.model.zones[0].far},{})),data);
  assert.equal(urls.length,2);
  assert.ok(urls.every(url=>url.pathname==='/api/v1/auxiliary/site-models/published'));
  assert.deepEqual(Object.fromEntries(urls[1].searchParams),{...local,sha256,setupRowVersion:versions.setupRowVersion});
});
test('download refuses a wrong byte count, altered bytes, malformed geometry and missing authorization',async t=>{
  const data=await sample(),model=manifest();
  let response;
  t.mock.method(globalThis,'fetch',async input=>requestUrl(input).searchParams.has('sha256')?response:Response.json(page(model)));
  model.bytes=data.length;
  model.sha256=createHash('sha256').update(data).digest('hex');
  const read=async()=>siteBytes((await readSite({...local,published:false})).model,{});
  response=new Response(data,{headers:{'Content-Type':'text/plain'}});
  await assert.rejects(read(),/格式/);
  response=binary(data.subarray(0,-4));
  await assert.rejects(read(),/大小/);
  model.sha256='0'.repeat(64);
  response=binary(data);
  await assert.rejects(read(),/摘要/);
  const broken=Buffer.from(data);broken[0]=0;
  response=binary(broken);
  model.sha256=createHash('sha256').update(broken).digest('hex');
  await assert.rejects(read(),/GLB/);
  response=Response.json({message:'无权限'},{status:403});
  await assert.rejects(read(),e=>e.status===403);
});
function chunkReceipt(part){
  const {projectId,uploadId,fileId,sha256,offset,totalBytes,contentBase64}=part;
  const nextOffset=offset+Buffer.from(contentBase64,'base64').length;
  return {schemaVersion:'1',projectId,uploadId,fileId,sha256,nextOffset,complete:nextOffset===totalBytes,activeRevisionChanged:false};
}
test('only new GLBs are chunked and the final PUT references previously saved assets without uploading them',async t=>{
  const data=await sample();
  const {file,bytes,sha256}=await importSite(new File([data],'zone.glb'),local.stationId);
  const before=manifest(),chunks=[],progress=[],methods=[];
  let submitted,readback;
  t.mock.method(globalThis,'fetch',async(input,init)=>{
    const url=requestUrl(input),method=init.method||'GET';
    methods.push(method);
    if(method==='GET'){
      assert.deepEqual(Object.fromEntries(url.searchParams),{...local,view:'manifest'});
      return Response.json(readback??page(before));
    }
    assert.equal(new Headers(init.headers).get('X-CSRF-Token'),'fixture');
    const body=JSON.parse(init.body);
    if(method==='POST'){
      assert.equal(url.pathname,'/api/v1/auxiliary/site-models/upload');
      assert.deepEqual(Object.fromEntries(url.searchParams),local);
      chunks.push(body);
      return Response.json(chunkReceipt(body));
    }
    assert.equal(url.pathname,'/api/v1/auxiliary/site-models/draft');
    submitted=body;
    const model=structuredClone(body.model);
    delete model.zones[0].far.uploadId;
    readback={...page(model),...after};
    return Response.json(receipt(body.operationId));
  });
  const {model}=await readSite({...local,published:false});
  const next={...model,zones:[{...model.zones[0],far:{file,bytes,sha256}}]};
  const result=await saveSite({...local,...versions,model:next,csrfToken:'fixture',onProgress:event=>progress.push(event)});
  const count=Math.ceil(data.length/MiB);
  assert.ok(count>=2&&data.length%MiB);
  assert.deepEqual(methods,['GET',...Array(count).fill('POST'),'PUT','GET']);
  assert.ok(chunks[0].uploadId);
  assert.deepEqual(progress[0],{loaded:0,total:data.length});
  for(const [index,part] of chunks.entries()){
    const offset=index*MiB,end=Math.min(offset+MiB,data.length);
    assert.equal(part.schemaVersion,'1');
    assert.equal(part.projectId,local.projectId);
    assert.equal(part.uploadId,chunks[0].uploadId);
    assert.equal(part.fileId,sha256);
    assert.equal(part.sha256,sha256);
    assert.equal(part.totalBytes,data.length);
    assert.equal(part.offset,offset);
    assert.deepEqual(Buffer.from(part.contentBase64,'base64'),data.subarray(offset,end));
    assert.deepEqual(progress[index+1],{loaded:end,total:data.length});
  }
  assert.equal(submitted.expectedRevisionRowVersion,versions.revisionRowVersion);
  assert.equal(submitted.expectedSetupRowVersion,versions.setupRowVersion);
  assert.deepEqual(submitted.model,{...before,zones:[{...before.zones[0],far:{bytes,sha256,uploadId:chunks[0].uploadId}}]});
  assert.deepEqual(JSON.parse(JSON.stringify(result)),readback);
});
test('a lost part may retry its own offset, while an invalid final chunk receipt prevents committing the draft',async t=>{
  const data=await sample(),model=await importSite(new File([data],'site.glb'),local.stationId);
  model.calibration=c;
  const parts=[];
  t.mock.method(globalThis,'fetch',async(input,init)=>{
    assert.equal(init.method,'POST');
    const part=JSON.parse(init.body);
    parts.push(part);
    if(parts.length===1)throw Error('模拟回执丢失');
    const result=chunkReceipt(part);
    if(result.complete)result.complete=false;
    return Response.json(result);
  });
  await assert.rejects(saveSite({...local,...versions,model,csrfToken:'fixture'}),/分块回执/);
  assert.equal(parts.length,Math.ceil(data.length/MiB)+1);
  assert.deepEqual(parts[0],parts[1]);
  assert.equal(chunkReceipt(parts.at(-1)).nextOffset,data.length);
});
test('editing only metadata skips binary requests and a changed far level makes readback unverifiable',async t=>{
  const model=manifest(),methods=[];
  t.mock.method(globalThis,'fetch',async(input,init)=>{
    methods.push(init.method||'GET');
    if(init.method==='PUT'){
      const body=JSON.parse(init.body);
      assert.deepEqual(body.model,model);
      return Response.json(receipt(body.operationId));
    }
    const different=structuredClone(model);
    different.zones[0].far=asset(77);
    return Response.json({...page(different),...after});
  });
  await assert.rejects(saveSite({...local,...versions,model,csrfToken:'fixture'}),error=>error.unknown&&!!error.operationId);
  assert.deepEqual(methods,['PUT','GET']);
});
test('site projection uses station, visible IDs, enabled modules and live quality without built-in bindings',()=>{
  const device={id:'e',stationId:'north',module:'water',name:'泵',status:'offline',statusLabel:'数据未知',card:{sample:{unknown:true}}};
  const snapshot={devices:[device],alarmReady:false,uncertainAlarmDeviceIds:new Set(),sites:{north:{modules:['water']}}};
  const model={stationId:'north',anchors:[{equipmentId:'e',point:[0,1,0]}]};
  const context={stationId:'north',equipmentIds:['e']};
  const [item]=siteProjection(snapshot,context,model);
  assert.equal(item.tone,'unknown');assert.match(item.status,/未知/);
  assert.deepEqual(siteProjection(snapshot,{...context,equipmentIds:[]},model),[]);
  assert.deepEqual(siteProjection(snapshot,context,{...model,stationId:'other'}),[]);
  assert.deepEqual(siteProjection({...snapshot,preview:true},context,model),[]);
  snapshot.sites.north.modules=[];
  assert.deepEqual(siteProjection(snapshot,context,model),[]);
});
test('publication and draft responses must belong to the requested station and revision',async t=>{
  for(const change of [{stationId:'east'},{revisionId:'other'},{schemaVersion:'2'},{model:{stationId:'east'}}]){
    t.mock.method(globalThis,'fetch',async()=>Response.json({schemaVersion:'1',...local,...versions,model:null,...change}));
    await assert.rejects(readSite({...local,published:true}),/不符/);
    t.mock.restoreAll();
  }
});
test('lost receipt checks the original operation and readback exactly once without resubmitting',async t=>{
  const methods=[];
  let operationId;
  const after={schemaVersion:'1',...local,revisionRowVersion:'9007199254740994',setupRowVersion:'43'};
  t.mock.method(globalThis,'fetch',async (url,init)=>{
    methods.push(init.method||'GET');
    if(init.method==='PUT'){
      assert.equal(init.headers['X-CSRF-Token'],'fixture');
      operationId=JSON.parse(init.body).operationId;
      throw Error('lost');
    }
    if(url.includes('/operation?')){
      assert.equal(new URL(url,'http://localhost').searchParams.get('operationId'),operationId);
      return Response.json({...after,operationId,action:'save',activeRevisionChanged:false,requestSha256:'a'.repeat(64)});
    }
    return Response.json({...after,model:null});
  });
  const saved=await saveSite({...local,...versions,model:null,csrfToken:'fixture'});
  assert.equal(saved.setupRowVersion,'43');
  assert.deepEqual(methods,['PUT','GET','GET']);
});
test('conflicts remain conflicts and unverifiable outcomes remain unknown',async t=>{
  for(const status of [409,503]){
    t.mock.method(globalThis,'fetch',async()=>Response.json({message:'error'},{status}));
    await assert.rejects(saveSite({...local,...versions,model:null,csrfToken:'fixture'}),
      error=>status===409?error.status===409&&!error.unknown:error.unknown&&!!error.operationId);
    t.mock.restoreAll();
  }
});
