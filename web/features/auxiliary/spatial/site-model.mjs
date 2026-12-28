import {randomUuid} from '../../../shared/crypto/browser-crypto.mjs';
import {invalidateChangedAuthority} from '../../../shared/lifecycle/authority-events.mjs';
import {createScadaRequester,ScadaApiError} from '../../../shared/http/scada-http.mjs';
import {verifiedSiteGlb} from './site-glb.mjs';


const root='/api/v1/auxiliary/site-models/';
const chunkSize=1024*1024,maxBytes=100*chunkSize;
const source=Symbol('site asset source');
const hash=value=>typeof value==='string'&&/^[a-f0-9]{64}$/.test(value);
const named=item=>typeof item?.name==='string'&&!!item.name.trim()&&[...item.name].length<=96&&!/\p{Cc}/u.test(item.name);
const validAsset=asset=>hash(asset?.sha256)&&Number.isSafeInteger(asset.bytes)&&asset.bytes>=32&&asset.bytes<=maxBytes
  &&(!asset.file||asset.file.size===asset.bytes)&&!('glbBase64' in asset);
const identifier=id=>typeof id==='string'&&/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(id);
const version=n=>typeof n==='string'&&/^(0|[1-9]\d{0,19})$/.test(n);
const vector=p=>Array.isArray(p)&&p.length===3&&p.every(v=>Number.isFinite(v)&&Math.abs(v)<=1e6);
const url=(path,params)=>root+path+'?'+new URLSearchParams(params);
const request=(url,options)=>createScadaRequester(globalThis.fetch,{timeoutMs:180000,retryBusyReads:true})(url,options);

function calibrationError(c){
  if(!vector(c?.origin)||!vector(c.axis))return '请在模型上拾取原点和方向点。';
  if(Math.hypot(c.axis[0]-c.origin[0],c.axis[2]-c.origin[2])<1e-6)return '两个基准点在水平面上重合，请重新选点。';
  if(![c.east,c.north,c.height].every(v=>Number.isFinite(v)&&Math.abs(v)<=1e8))return '请填写有效的原点东、北坐标和高程。';
  if(!Number.isFinite(c.distance)||c.distance<.001||c.distance>1e6)return '实测水平距离应在 0.001 至 1000000 米之间。';
  if(!Number.isFinite(c.bearing)||c.bearing<0||c.bearing>=360)return '请填写从正北顺时针量起的方位角，范围为 0° 至小于 360°。';
  return '';
}

// Model +X is east and -Z is north before applying the surveyed bearing.
// Project on the model baseline and its clockwise perpendicular, then rotate
// the two components into site east/north. Height uses the same scale.
export function siteCoordinates(c,point){
  if(calibrationError(c)||!vector(point))return null;
  const [x0,y0,z0]=c.origin;
  const dx=c.axis[0]-x0,dz=c.axis[2]-z0,span=Math.hypot(dx,dz);
  const scale=c.distance/span,angle=c.bearing*Math.PI/180;
  const x=point[0]-x0,z=point[2]-z0;
  const along=(x*dx+z*dz)*scale/span,right=(z*dx-x*dz)*scale/span;
  return [c.east+along*Math.sin(angle)+right*Math.cos(angle),
    c.north+along*Math.cos(angle)-right*Math.sin(angle),c.height+(point[1]-y0)*scale];
}

function assetsOf(model){
  return [model,...(model.zones??[])].flatMap(scene=>scene.far?[scene,scene.far]:[scene]);
}
export function siteSize(model){
  return model?assetsOf(model).reduce((sum,item)=>sum+item.bytes,0):0;
}
export function siteError(model){
  if(model?.schemaVersion!==1||!identifier(model.stationId)||!named(model)||!validAsset(model))return '现场模型信息无效。';
  if(model.zones!==undefined&&(!Array.isArray(model.zones)||model.zones.length>12))return '每站最多 12 个分区。';
  const scenes=new Set();
  for(const zone of model.zones??[]){
    if(!identifier(zone?.id)||scenes.has(zone.id)||!named(zone)||!validAsset(zone))return '分区模型无效或分区编号重复。';
    scenes.add(zone.id);
  }
  for(const scene of [model,...(model.zones??[])]){
    if(scene.far!==undefined&&!validAsset(scene.far))return '远景模型信息无效。';
  }
  if(siteSize(model)>128*chunkSize)return '模型原始文件合计超过 128 MiB。';
  const error=calibrationError(model.calibration);
  if(error)return error;
  if(!Array.isArray(model.anchors)||model.anchors.length>512)return '每站最多支持 512 个设备锚点。';
  const ids=new Set();
  for(const pin of model.anchors){
    if(!identifier(pin?.equipmentId)||!vector(pin.point)||ids.has(pin.equipmentId))return '设备锚点无效或重复。';
    ids.add(pin.equipmentId);
  }
  return '';
}
function encodeBase64(bytes){
  let result='';
  const view=new Uint8Array(bytes);
  for(let i=0;i<view.length;i+=24576)result+=btoa(String.fromCharCode(...view.subarray(i,i+24576)));
  return result;
}
// Move large buffers to a short-lived worker. Buffer ownership comes back
// after preflight so Three.js can parse it without another network read.
async function inspectBytes(bytes,signal){
  signal?.throwIfAborted();
  if(typeof Worker==='undefined'||bytes.byteLength<chunkSize){
    const {inspect}=await import('./site-inspect.mjs');
    return {bytes,sha256:inspect(bytes)};
  }
  const worker=new Worker(new URL('./site-inspect-worker.mjs',import.meta.url),{type:'module'});
  let abort;
  try{
    return await new Promise((resolve,reject)=>{
      abort=()=>reject(signal.reason);
      signal?.addEventListener('abort',abort,{once:true});
      worker.onerror=()=>reject(Error('无法启动模型校验，请刷新后重试。'));
      worker.onmessage=({data})=>data.error?reject(Error(data.error)):resolve(data);
      worker.postMessage(bytes,[bytes]);
    });
  }finally{
    signal?.removeEventListener('abort',abort);
    worker.terminate();
  }
}
export async function importSite(file,stationId,{signal}={}){
  if(!identifier(stationId)||!file||!file.name?.toLowerCase().endsWith('.glb'))throw Error('请选择 GLB 2.0 文件。');
  if(!file.size||file.size>maxBytes)throw Error('GLB 文件不能为空，最大为 100 MiB。');
  const {sha256}=await inspectBytes(await file.arrayBuffer(),signal);
  const name=[...file.name.slice(0,-4).trim()].slice(0,96).join('')||'现场模型';
  return {schemaVersion:1,stationId,name,sha256,bytes:file.size,file,anchors:[],
    calibration:{origin:null,axis:null,east:0,north:0,height:0,distance:'',bearing:''}};
}

async function download(asset,signal){
  const origin=asset[source];
  if(!origin)throw Error('模型来源已失效，请重新读取。');
  const {path,...params}=origin;
  const timer=AbortSignal.timeout(180000);
  try{
    const response=await fetch(url(path,{...params,sha256:asset.sha256}),{
      credentials:'same-origin',cache:'no-store',signal:signal?AbortSignal.any([signal,timer]):timer
    });
    if(!response.ok){
      const error=await response.json().catch(()=>({}));
      invalidateChangedAuthority(error.code);
      throw new ScadaApiError(response.status,error.message||'模型下载失败。',error.code);
    }
    const length=response.headers.get('content-length');
    if(response.headers.get('content-type')?.split(';')[0]!=='model/gltf-binary'||length!==null&&Number(length)!==asset.bytes)
      throw Error('模型响应格式或大小与清单不符。');
    return await response.arrayBuffer();
  }catch(error){
    if(timer.aborted)throw Error('模型下载超时，请重试。');
    throw error;
  }
}
export async function siteBytes(asset,{signal}={}){
  if(!validAsset(asset))throw Error('模型文件信息无效。');
  signal?.throwIfAborted();
  const buffer=asset.file?await asset.file.arrayBuffer():await download(asset,signal);
  if(buffer.byteLength!==asset.bytes)throw Error('模型大小与清单不符。');
  const result=await inspectBytes(buffer,signal);
  if(result.sha256!==asset.sha256)throw Error('模型摘要不匹配，请重新导入。');
  return verifiedSiteGlb(result.bytes);
}

function validResponse(body,projectId,revisionId){
  return body?.schemaVersion==='1'&&body.projectId===projectId&&body.revisionId===revisionId
    &&version(body.revisionRowVersion)&&body.revisionRowVersion!=='0'&&version(body.setupRowVersion);
}

export async function readSite({projectId,revisionId,stationId,published,signal}){
  const path=published?'published':'draft';
  const result=await request(url(path,{projectId,revisionId,stationId,view:'manifest'}),{signal});
  if(!validResponse(result,projectId,revisionId)||result.stationId!==stationId||
    result.model!==null&&(result.model?.stationId!==stationId||siteError(result.model)))
    throw new ScadaApiError(502,'现场模型所属站点、版本或标定信息不符。');
  if(result.model){
    const remote={path,projectId,revisionId,stationId,setupRowVersion:result.setupRowVersion};
    for(const asset of assetsOf(result.model))asset[source]=remote;
  }
  return result;
}
function sameSite(a,b){
  if(!a||!b)return a===b;
  const anchors=new Map(a.anchors.map(pin=>[pin.equipmentId,pin.point]));
  const equal=(x,y)=>x.sha256===y.sha256&&x.bytes===y.bytes&&x.far?.sha256===y.far?.sha256&&x.far?.bytes===y.far?.bytes;
  const zones=b.zones??[];
  return a.name===b.name&&equal(a,b)&&(a.zones??[]).length===zones.length&&
    zones.every((z,i)=>z.id===a.zones[i].id&&z.name===a.zones[i].name&&equal(z,a.zones[i]))&&a.anchors.length===b.anchors.length&&
    b.anchors.every(pin=>JSON.stringify(pin.point)===JSON.stringify(anchors.get(pin.equipmentId)))&&
    Object.keys(a.calibration).every(k=>JSON.stringify(a.calibration[k])===JSON.stringify(b.calibration[k]));
}
async function uploadFiles(model,scope,csrfToken,signal,onProgress){
  const uploads=new Map(),files=new Map();
  for(const item of assetsOf(model))if(item.file)files.set(item.sha256,item);
  const total=[...files.values()].reduce((sum,item)=>sum+item.bytes,0);
  let loaded=0;
  if(total)onProgress?.({loaded,total});
  for(const [sha256,{file,bytes}] of files){
    const uploadId=randomUuid();
    for(let offset=0;offset<bytes;offset+=chunkSize){
      signal?.throwIfAborted();
      const end=Math.min(bytes,offset+chunkSize);
      const part=await file.slice(offset,end).arrayBuffer();
      const body=JSON.stringify({schemaVersion:'1',projectId:scope.projectId,uploadId,fileId:sha256,sha256,
        totalBytes:bytes,offset,contentBase64:encodeBase64(part)});
      const send=()=>request(url('upload',scope),{method:'POST',signal,body,
        headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken}});
      let receipt;
      try{receipt=await send();}
      catch(error){
        // One identical offset can be retried. Never retry the draft PUT.
        if(signal?.aborted||error.status>0&&error.status<500)throw error;
        receipt=await send();
      }
      if(receipt?.schemaVersion!=='1'||receipt.projectId!==scope.projectId||receipt.uploadId!==uploadId
        ||receipt.fileId!==sha256||receipt.sha256!==sha256||receipt.nextOffset!==end
        ||receipt.complete!==(end===bytes)||receipt.activeRevisionChanged!==false)throw Error('模型分块回执与上传文件不符。');
      loaded+=part.byteLength;
      onProgress?.({loaded,total});
    }
    uploads.set(sha256,uploadId);
  }
  const asset=({sha256,bytes})=>({sha256,bytes,uploadId:uploads.get(sha256)});
  const scene=item=>({name:item.name,...asset(item),far:item.far?asset(item.far):undefined});
  const {schemaVersion,stationId,anchors,calibration,zones}=model;
  return {schemaVersion,stationId,anchors,calibration,...scene(model),zones:zones?.map(z=>({id:z.id,...scene(z)}))};
}

export async function saveSite({projectId,revisionId,stationId,revisionRowVersion,setupRowVersion,csrfToken,model,signal,onProgress}){
  if(model!==null){
    const error=siteError(model);
    if(error||model.stationId!==stationId)throw Error(error||'现场模型与当前站点不一致。');
    model=await uploadFiles(model,{projectId,revisionId,stationId},csrfToken,signal,onProgress);
  }
  const operationId=randomUuid();
  const body=JSON.stringify({schemaVersion:'1',projectId,revisionId,stationId,model,operationId,
    expectedRevisionRowVersion:revisionRowVersion,expectedSetupRowVersion:setupRowVersion});
  let receipt;
  try{
    receipt=await request(url('draft',{projectId}),{signal,method:'PUT',body,
      headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken}});
  }catch(error){
    if(error.status>=400&&error.status<500)throw error;
  }
  try{
    // A write with a lost reply is never replayed by the browser.
    if(!receipt)receipt=await request(url('operation',{projectId,operationId}),{signal});
    if(!validResponse(receipt,projectId,revisionId)||receipt.operationId!==operationId||receipt.action!=='save'
      ||receipt.activeRevisionChanged!==false||!/^[a-f0-9]{64}$/.test(receipt.requestSha256)
      ||BigInt(receipt.revisionRowVersion)!==BigInt(revisionRowVersion)+1n
      ||BigInt(receipt.setupRowVersion)!==BigInt(setupRowVersion)+1n)throw Error();
    const readback=await readSite({projectId,revisionId,stationId,published:false,signal});
    if(receipt.setupRowVersion!==readback.setupRowVersion||receipt.revisionRowVersion!==readback.revisionRowVersion
      ||!sameSite(model,readback.model))throw Error();
    return readback;
  }catch(error){
    throw Object.assign(new ScadaApiError(error.status||0,'尚未核实现场模型保存结果，请重新打开核对。操作 ID '+operationId),{unknown:true,operationId});
  }
}
