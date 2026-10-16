import {createScadaRequester, ScadaApiError} from '../common/scada-http.mjs';
import {createCadWorkerClient} from '../../features/screens/cad-worker-client.mjs';
const id = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
const version = value => typeof value === 'string' && /^(0|[1-9][0-9]{0,19})$/.test(value) && BigInt(value) < 18446744073709551615n;
export function createSetupClient({projectId, csrfToken, fetchImpl, isCurrent = () => true, makeId = () => 'op-' + crypto.randomUUID()}) {
  if (!id(projectId)) throw Error('工程标识无效。');
  const request = createScadaRequester(fetchImpl);
  const check = result => {if (!isCurrent()) throw new ScadaApiError(0,'工程或会话已切换。');if (result?.schemaVersion !== '1' || result.projectId !== projectId) throw new ScadaApiError(502,'工程响应无法核验。');return result;};
  const get = async (path, query) => check(await request('/api/v1/engineering/' + path + '?' + new URLSearchParams({projectId,...query})));
  const receipt = (r, fields, action) => {check(r);if(r.operationId!==fields.operationId || r.revisionId!==fields.revisionId || r.action!==action || !version(r.setupRowVersion) || !version(r.revisionRowVersion) || r.setupRowVersion==='0' || r.revisionRowVersion==='0')throw new ScadaApiError(502,'保存凭证无法核验。');return r;};
  async function write(action, fields) {
    if(!isCurrent())throw new ScadaApiError(0,'工程或会话已切换。');
    fields={...fields,operationId:makeId()};
    try {return receipt(await request('/api/v1/engineering/' + (action==='save'?'setup':action) + '?' + new URLSearchParams({projectId}),{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify({schemaVersion:'1',projectId,...fields})}),fields,action);}
    catch(error){
      if(!isCurrent())throw error;
      if(![0,502,503,504].includes(error.status))throw error;
      try {return receipt(await get('operation',{operationId:fields.operationId}),fields,action);}
      catch(lookup){const uncertain=new ScadaApiError(lookup.status,`保存结果待核验（操作 ${fields.operationId}），请重新读取工程后继续。`);uncertain.operationId=fields.operationId;throw uncertain;}
    }
  }
  return {
    read: async revisionId => {const r=await get('setup',{revisionId});if(r.revisionId!==revisionId || !version(r.revisionRowVersion)||!version(r.setupRowVersion)||!Array.isArray(r.nodeIds)||!r.nodeIds.every(id))throw new ScadaApiError(502,'工程版本或节点目录无法核验。');return r;},
    initialize: fields => write('initialize',fields), save: fields => write('save',fields), generate: fields => write('generate',fields),
    plan: async fields => {const r=check(await request('/api/v1/engineering/plan?'+new URLSearchParams({projectId}),{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify({schemaVersion:'1',projectId,...fields})}));
      if(r.revisionId!==fields.revisionId||r.revisionRowVersion!==fields.expectedRevisionRowVersion||r.setupRowVersion!==fields.expectedSetupRowVersion||typeof r.ready!=='boolean'||!Array.isArray(r.issues)||!Array.isArray(r.files)||!Array.isArray(r.candidates)||!Array.isArray(r.channels)||!/^[a-f0-9]{64}$/.test(r.planSha256)||!/^[a-f0-9]{64}$/.test(r.planToken))throw new ScadaApiError(502,'检查结果无法核验。');return r;},
  };
}
export function emptySetup(projectId,scheme='auxiliary'){return {schemaVersion:1,projectId,scheme,sources:[],drawings:[],resolutions:{}};}
export function newSource(){return {channelId:'channel-'+crypto.randomUUID(),name:'采集通道',vendor:'',protocolId:'iec104',nodeId:'',remoteAddress:'',port:0,commonAddress:0,stationTimeZone:'UTC',equipmentCode:'',equipmentName:'',category:'general',stationCode:'site',stationName:'',files:[]};}
export async function readSetupFile(file, drawing=false,{cadReaderFactory=createCadWorkerClient,convertDwg}={}) {
  if(file.size===0||file.size>2*1024*1024)throw Error('每个文件须为 1 字节至 2 MiB。');
  const format=file.name.split('.').pop().toLowerCase();if(!(drawing?['dxf','dwg']:['csv','tsv','xlsx']).includes(format))throw Error(drawing?'CAD 原文件支持 ASCII DXF / DWG。':'点表支持 UTF-8 CSV / TSV 和 XLSX。');
  if(drawing){if(format==='dwg'&&!convertDwg)throw Error('服务器尚未启用 DWG 转换，请先导出 ASCII DXF。');const converted=format==='dwg'?await convertDwg(file):file;const reader=cadReaderFactory();try{await reader.load(converted);}finally{reader.close();}}
  const bytes=new Uint8Array(await file.arrayBuffer());const hash=Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',bytes)),b=>b.toString(16).padStart(2,'0')).join('');
  let binary='';for(let n=0;n<bytes.length;n+=16384)binary+=String.fromCharCode(...bytes.subarray(n,n+16384));
  return {fileId:'file-'+crypto.randomUUID(),name:file.name,format,contentBase64:btoa(binary),sha256:hash,sheetName:'',headerRow:1,mapping:{},defaults:{}};
}
