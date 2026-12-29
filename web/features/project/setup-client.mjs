import {createConfigurationJournal} from './configuration-journal.mjs';
import {validPointFileCheck,checkedPreviewPage} from './point-file-check.mjs';
import {randomUuid,sha256Hex} from '../../shared/crypto/browser-crypto.mjs';
import {recoverPublicationRead} from './publication-read.mjs';
import {stateDefaultsPageView,stateCategories} from './state-defaults-model.mjs';
import {createScadaRequester, ScadaApiError} from '../../shared/http/scada-http.mjs';
import {createCadWorkerClient} from '../screens/cad-worker-client.mjs';
import {unknownWriteStatus} from './pending-write.mjs';
const invalidSetupResponse=message=>Object.assign(new ScadaApiError(502,message),{invalidEvidence:true});
const id = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
const version = value => typeof value === 'string' && /^(0|[1-9][0-9]{0,19})$/.test(value) && BigInt(value) < 18446744073709551615n;
function validIdentityReviews(reviews,issues) {
  if(reviews===undefined)return true;
  if(!Array.isArray(reviews)||reviews.length>200)return false;
  const keys=new Set();
  return reviews.every(review=>{
    if(!review||!id(review.fileId)||!id(review.channelId)||typeof review.resolutionKey!=='string'||!/^auto-identity\.[a-f0-9]{64}$/.test(review.resolutionKey)
      ||keys.has(review.resolutionKey)||!Number.isInteger(review.pointCount)||review.pointCount<1||review.pointCount>10000
      ||!Array.isArray(review.changes)||!review.changes.length||review.changes.length>review.pointCount
      ||!issues.some(issue=>issue?.code==='AUTO_IDENTITY_REVIEW'&&issue.resolutionKey===review.resolutionKey&&issue.fileId===review.fileId&&issue.channelId===review.channelId))return false;
    keys.add(review.resolutionKey);const pointIds=new Set();
    return review.changes.every(change=>{
      if(!change||!id(change.pointId)||pointIds.has(change.pointId)||typeof change.sheetName!=='string'||change.sheetName.length>128
        ||!Number.isInteger(change.row)||change.row<1||change.row>11000||!Number.isInteger(change.ioa)||change.ioa<0||change.ioa>16777215
        ||!['oldName','currentName','newName','oldUnit','currentUnit','newUnit','type'].every(key=>typeof change[key]==='string'&&change[key].length<=200))return false;
      pointIds.add(change.pointId);return true;
    });
  });
}
export function createSetupClient({projectId, csrfToken, fetchImpl, isCurrent = () => true, onRecovery = () => {}, makeId = () => 'op-' + randomUuid(),actorUserId='admin',journalOptions}) {
  if (!id(projectId)) throw Error('工程标识无效。');
  const journal=createConfigurationJournal({key:`powercomm.configuration:engineering:${actorUserId}:${projectId}`,scope:`engineering:${actorUserId}:${projectId}`,...journalOptions});
  const request = createScadaRequester(fetchImpl,{timeoutMs:240000});
  // Interactive reads and import checks do not reconcile a write receipt.
  const shortRequest = createScadaRequester(fetchImpl,{retryBusyReads:true});
  const check = result => {if (!isCurrent()) throw new ScadaApiError(0,'工程或会话已切换。');if (result?.schemaVersion !== '1' || result.projectId !== projectId) throw invalidSetupResponse('工程响应无法核验。');return result;};
  const url = (path, query) => '/api/v1/engineering/' + path + '?' + new URLSearchParams({projectId,...query});
  const get = (path, query, missing=false) => recoverPublicationRead(async()=>check(await request(url(path,query))),{current:isCurrent,missing,onRetry:onRecovery});
  const receipt = (r, fields, action) => {check(r);if(r.operationId!==fields.operationId || r.revisionId!==fields.revisionId || r.action!==action || !version(r.setupRowVersion) || !version(r.revisionRowVersion) || r.setupRowVersion==='0' || r.revisionRowVersion==='0')throw invalidSetupResponse('保存凭证无法核验。');return r;};
  async function write(action, fields) {
    if(!isCurrent())throw new ScadaApiError(0,'工程或会话已切换。');
    fields={...fields,operationId:fields.operationId||makeId()};
    return journal.lock(async()=>{
      if(!isCurrent())throw new ScadaApiError(0,'工程或会话已切换。');
      const record=journal.begin(action,{operationId:fields.operationId,revisionId:fields.revisionId});
      let result;
      try {result=receipt(await request('/api/v1/engineering/' + (action==='save'?'setup':action) + '?' + new URLSearchParams({projectId}),{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify({schemaVersion:'1',projectId,...fields})}),fields,action);}
      catch(error){
        if(!isCurrent())throw error;
        if(!unknownWriteStatus(error)){journal.clear(record);throw error;}
        try {result=receipt(await get('operation',{operationId:fields.operationId},true),fields,action);}
        catch(lookup){const uncertain=new ScadaApiError(lookup.status,`暂时无法核验保存回执（操作 ${fields.operationId}）；已保留本次操作，不会重复保存。`);uncertain.operationId=fields.operationId;throw uncertain;}
      }
      try{journal.clear(record);}catch(error){error.operationId=fields.operationId;throw error;}return result;
    });
  }
  async function uploadChunks(format,{fileId,sha256,bytes}) {
      const uploadId='upload-'+randomUuid();
      for(let offset=0;offset<bytes.length;offset+=1024*1024){
        const chunk=bytes.subarray(offset,Math.min(bytes.length,offset+1024*1024));let binary='';for(let i=0;i<chunk.length;i+=16384)binary+=String.fromCharCode(...chunk.subarray(i,i+16384));
        const options={method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify({schemaVersion:'1',projectId,uploadId,fileId,sha256,totalBytes:bytes.length,offset,contentBase64:btoa(binary)})};
        if(!isCurrent())throw new ScadaApiError(0,'工程或会话已切换。');
        let result;try{result=await request('/api/v1/engineering/'+format+'-upload?'+new URLSearchParams({projectId}),options);}catch(error){
          if(![0,502,503,504].includes(error.status)||!isCurrent())throw error;
          // Exact replay of one idempotent offset, never a new formal save.
          result=await request('/api/v1/engineering/'+format+'-upload?'+new URLSearchParams({projectId}),options);
        }
        check(result);if(result.uploadId!==uploadId||result.fileId!==fileId||result.sha256!==sha256||result.nextOffset!==offset+chunk.length||result.complete!==(offset+chunk.length===bytes.length))throw invalidSetupResponse('文件分块回执无法核验。');
      }return {uploadId};
  }
  return {
    pendingOperation:()=>journal.read(),
    recoverOperation:({retain=false}={})=>journal.lock(async()=>{
      const record=journal.read();if(!record)return null;
      if(!['save','generate','initialize'].includes(record.action)||!id(record.ref.operationId)||!id(record.ref.revisionId))throw Error('原配置操作身份无法核验。');
      const result=receipt(await get('operation',{operationId:record.ref.operationId},true),record.ref,record.action);
      if(!retain)journal.clear(record);return result;
    }),
    acknowledgeOperation:result=>journal.lock(()=>{const record=journal.read();if(!record)throw Error('原操作记录已变化。');receipt(result,record.ref,record.action);journal.clear(record);}),
    read: async (revisionId, signal) => {
      if (!isCurrent()) throw new ScadaApiError(0,'工程或会话已切换。');
      const r=signal?check(await shortRequest(url('setup',{revisionId}),{signal})):await get('setup',{revisionId});
      if(r.revisionId!==revisionId||!version(r.revisionRowVersion)||!version(r.setupRowVersion)||!Array.isArray(r.nodeIds)||!r.nodeIds.every(id))
        throw invalidSetupResponse('工程版本或节点目录无法核验。');
      return r;
    },
    stateDefaultsPage: async (fields,signal) => {
      if(!isCurrent())throw new ScadaApiError(0,'工程或会话已切换。');
      const query={...fields,projectId,channelId:fields.channelId||'',category:fields.category||'',text:(fields.text||'').trim(),expectedPreviewSha256:fields.expectedPreviewSha256||''};
      if(!id(query.revisionId)||!version(query.expectedRevisionRowVersion)||query.expectedRevisionRowVersion==='0'||!version(query.expectedSetupRowVersion)||query.expectedSetupRowVersion==='0'
        ||query.page!=='last'&&(!Number.isInteger(query.page)||query.page<1||query.page>2147483647)
        ||!Number.isInteger(query.limit)||query.limit<1||query.limit>100||query.channelId&&!id(query.channelId)
        ||query.category&&!stateCategories.includes(query.category)||query.text.length>128||/[\x00-\x1f]/.test(query.text)
        ||query.expectedPreviewSha256&&!/^[a-f0-9]{64}$/.test(query.expectedPreviewSha256)||query.page!==1&&!query.expectedPreviewSha256)throw new ScadaApiError(400,'预览分页参数无效，请重新预览。');
      const body=check(await request('/api/v1/engineering/state-defaults/page?'+new URLSearchParams({projectId}),{method:'POST',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify({schemaVersion:'1',...query})}));
      const result=stateDefaultsPageView(body,query);if(!result)throw invalidSetupResponse('预览分页、范围或版本无法核验，请重新预览。');return result;
    },
    operation: operationId=>get('operation',{operationId}),
    uploadPdf: fields=>uploadChunks('pdf',fields),
    async uploadScl(file) {
      if(!file || !/\.(scd|cid|icd|scl)$/i.test(file.name)||file.size<16||file.size>128*1024*1024)throw Error('请选择 128 MiB 以内的 SCD、CID、ICD 或 SCL 文件。');
      const bytes=new Uint8Array(await file.arrayBuffer()),sha256=await sha256Hex(bytes);
      const fileId='scl-'+sha256.slice(0,40);
      const {uploadId}=await uploadChunks('scl',{fileId,sha256,bytes});
      return {name:file.name,bytes:file.size,sha256,fileId,uploadId};
    },
    async sclCatalog(original,{revisionId='',ied='',accessPoint='',offset=0,report=''}={}) {
      if(!isCurrent())throw Error('工程或会话已切换。');
      const fields={projectId,revisionId,ied,accessPoint,offset,report,uploadId:original.uploadId||'',fileId:original.fileId,sha256:original.sha256};
      const r=check(await request('/api/v1/engineering/scl-catalog?'+new URLSearchParams({projectId}),{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify({schemaVersion:'1',...fields})}));
      if(r.sha256!==original.sha256||r.ied!==ied||r.accessPoint!==accessPoint||r.offset!==offset||!Number.isSafeInteger(r.total)||r.total<0
        ||!(ied?Array.isArray(r.reports)&&Array.isArray(r.points):Array.isArray(r.devices)))throw invalidSetupResponse('SCL 目录范围无法核验。');
      return r;
    },
    initialize: fields => write('initialize',fields), save: fields => write('save',fields), generate: fields => write('generate',fields),
    previewPointFile: async ({channelId,file,preview,signal}) => {
      if(!isCurrent())throw new ScadaApiError(0,'工程或会话已切换。');
      const page=check(await shortRequest(url('check-point-file'),{method:'POST',signal,
        headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},
        body:JSON.stringify({schemaVersion:'1',projectId,channelId,file,preview})}));
      return checkedPreviewPage(page,{channelId,file,preview});
    },
    checkPointFile: async ({channelId,file}) => {
      if(!isCurrent())throw new ScadaApiError(0,'工程或会话已切换。');
      const r=check(await shortRequest(url('check-point-file'),{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify({schemaVersion:'1',projectId,channelId,file})}));
      if(!validPointFileCheck(r,{channelId,file}))throw invalidSetupResponse('点表检查结果无法核验，请重新选择文件。');
      return r;
    },
    publicationCapability: async (revisionId,nodeId,expectedRevisionRowVersion) => {
      if(!id(revisionId)||!id(nodeId))throw new ScadaApiError(422,'无法确定采集节点，请先核对采集节点配置。');
      const r=check(await request('/api/v1/draft-artifacts?'+new URLSearchParams({projectId,revisionId,nodeId})));
      if(r.revisionId!==revisionId||r.nodeId!==nodeId||!version(r.revisionRowVersion)||r.revisionRowVersion!==expectedRevisionRowVersion||typeof r.bundlePreparationEnabled!=='boolean')throw invalidSetupResponse('发布条件未能核验或草稿已变化，请重新读取后重试。');
      return r.bundlePreparationEnabled;
    },
    plan: async fields => {const r=check(await request('/api/v1/engineering/plan?'+new URLSearchParams({projectId}),{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify({schemaVersion:'1',projectId,...fields})}));
      if(r.revisionId!==fields.revisionId||r.revisionRowVersion!==fields.expectedRevisionRowVersion||r.setupRowVersion!==fields.expectedSetupRowVersion||typeof r.ready!=='boolean'||!Array.isArray(r.issues)||!Array.isArray(r.files)||!Array.isArray(r.candidates)||!Array.isArray(r.channels)||!validIdentityReviews(r.identityReviews,r.issues)||!/^[a-f0-9]{64}$/.test(r.planSha256)||!/^[a-f0-9]{64}$/.test(r.planToken)||(fields.detail==='automatic'&&(!['automatic','full'].includes(r.planDetail)||r.planDetail==='automatic'&&!r.ready)))throw invalidSetupResponse('检查结果无法核验。');return r;},
  };
}
export function setupInputLimits(scheme){const large=scheme==='central'||scheme==='forward';return {sources:large?100:16,files:large?200:32,filesPerSource:32,rawBytes:(scheme==='forward'?40:8)*1024*1024};}
export function validateSetupFiles(data){
  const limits=setupInputLimits(data.scheme);
  if(data.drawings.length>(data.scheme==='auxiliary'?32:8))throw Error('图纸数量超过当前业务预算。');
  if(data.drawings.filter(f=>f.format==='pdf').reduce((n,f)=>n+(f.size|| (f.contentBase64?f.contentBase64.length*3/4:0)),0)>128*1024*1024)throw Error('PDF 原件合计不得超过128 MiB。');
  if(data.sources.length>limits.sources||data.sources.reduce((n,s)=>n+s.files.length,0)>limits.files)throw Error(`最多 ${limits.sources} 个通道、${limits.files} 份点表；${data.scheme==='forward'?'每个采集装置只能使用一个点表。':'同一通道可以添加多份点表。'}`);
  if(data.scheme==='forward'&&data.sources.some(s=>s.files.length>1))throw Error('一个采集装置只能使用一个点表；其他点表请分别添加采集通道。');
  if(data.sources.some(s=>s.files.length>limits.filesPerSource))throw Error('每个通道最多 32 份点表。');
  const all=[...data.drawings,...data.sources.flatMap(s=>s.files)];
  const total=all.filter(f=>f.format!=='pdf').reduce((n,f)=>n+(f.contentBase64?f.contentBase64.length*3/4-(f.contentBase64.endsWith('==')?2:f.contentBase64.endsWith('=')?1:0):f.size||0),0);
  if(total>limits.rawBytes)throw Error(`全部非 PDF 原始文件合计不得超过 ${limits.rawBytes/1024/1024} MiB。`);
}
export function emptySetup(projectId,scheme='auxiliary'){return {schemaVersion:1,projectId,scheme,sources:[],drawings:[],resolutions:{}};}
export function newSource(){return {channelId:'channel-'+randomUuid(),name:'采集通道',vendor:'',protocolId:'iec104',nodeId:'',remoteAddress:'',port:0,commonAddress:0,stationTimeZone:'UTC',equipmentCode:'',equipmentName:'',category:'general',stationCode:'site',stationName:'',files:[]};}
export async function readSetupFile(file, drawing=false,{cadReaderFactory=createCadWorkerClient,convertDwg,uploadPdf,fileId='file-'+randomUuid()}={}) {
  const format=file.name.split('.').pop().toLowerCase(),limit=drawing&&format==='pdf'?128*1024*1024:2*1024*1024;
  if(file.size===0||file.size>limit)throw Error(drawing&&format==='pdf'?'PDF 原件须为 1 字节至 128 MiB。':'每个文件须为 1 字节至 2 MiB。');if(!(drawing?['dxf','dwg','pdf']:['csv','tsv','xls','xlsx','txt']).includes(format))throw Error(drawing?'图纸原文件支持 PDF / ASCII DXF / DWG。':'点表支持 UTF-8 CSV / TSV、XLS / XLSX，或逗号 / 制表符分隔的 UTF-8 TXT。');
  if(drawing&&format!=='pdf'){if(format==='dwg'&&!convertDwg)throw Error('服务器尚未启用 DWG 转换，请先导出 ASCII DXF。');const converted=format==='dwg'?await convertDwg(file):file;const reader=cadReaderFactory();try{await reader.load(converted);}finally{reader.close();}}
  const bytes=new Uint8Array(await file.arrayBuffer());
  if(format==='pdf'){const decode=new TextDecoder('latin1');if(!decode.decode(bytes.subarray(0,8)).startsWith('%PDF-')||!decode.decode(bytes.subarray(Math.max(0,bytes.length-4096))).includes('%%EOF'))throw Error('PDF 文件头尾无效，文件可能损坏。');}
  const hash=await sha256Hex(bytes);
  if(format==='pdf'&&uploadPdf)return {fileId,name:file.name,format,sha256:hash,sheetName:'',headerRow:1,mapping:{},defaults:{},...await uploadPdf({fileId,sha256:hash,bytes})};
  let binary='';for(let n=0;n<bytes.length;n+=16384)binary+=String.fromCharCode(...bytes.subarray(n,n+16384));
  return {fileId,name:file.name,format,contentBase64:btoa(binary),sha256:hash,sheetName:'',headerRow:1,mapping:{},defaults:{}};
}
