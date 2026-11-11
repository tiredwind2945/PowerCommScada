// Wizard form state. The engineering adapter creates the versioned API input.
import {hostValid as reviewHostValid} from '../../../shared/validation/host.mjs';
export const NEW_PROJECT_STORAGE = 'powercomm.new-auxiliary-project-review.v1';
export const acquisitionProtocols = Object.freeze([
  {id:'iec104',label:'IEC 60870-5-104',note:'当前正式自动组态支持 IEC104 输入。'},
  {id:'iec61850',label:'IEC 61850 MMS',note:'此处评审参数交互；自动导入组态仍待接入。'},
  {id:'modbus-tcp',label:'Modbus TCP',note:'此处评审参数交互；自动导入组态仍待接入。'},
  {id:'other',label:'其他协议',note:'记录协议名称及接入说明，后续按适配能力检查。'}
]);
export const forwardingProtocols = Object.freeze([
  {id:'iec104-server',label:'IEC104 Server'},
  {id:'modbus-tcp-server',label:'Modbus TCP Server（只读）'},
  {id:'udp-sender',label:'UDP Sender'}
]);
const id=prefix=>`${prefix}-${crypto.randomUUID()}`;
export function newAcquisitionSource(index=1){return {
  id:id('source'),name:`采集来源 ${index}`,protocolId:'iec104',nodeId:'',matchKey:'',files:[],addressingNote:'',encodingNote:'',
  connections:{iec104:{host:'',port:'2404',commonAddress:'',timeZone:'Asia/Shanghai'},
    'modbus-tcp':{host:'',port:'502',unitId:'',byteOrder:''},
    iec61850:{host:'',port:'102',iedName:''},other:{name:'',description:''}}
};}
export function newForwardingTarget(index=1){return {
  id:id('destination'),name:`上送目标 ${index}`,protocolId:'',nodeId:'',addressPolicy:'after_recognition',sendPolicy:'onChange',periodSeconds:'10',
  connections:{'iec104-server':{host:'',port:'2404',commonAddress:'',timeZone:'Asia/Shanghai'},
    'modbus-tcp-server':{host:'',port:'502',unitId:''},'udp-sender':{host:'',port:''}}
};}
export function newAuxiliaryProject(){return {reviewSchemaVersion:1,businessType:'auxiliary',name:'',stationName:'',acquisitionMode:'collect',sources:[newAcquisitionSource()],targets:[],drawings:[]};}
export function auxiliaryQuickSetupUnsupported(value){
 const draft=value?.auxiliaryDraft||value;
 return !!draft && ((draft.acquisitionMode && draft.acquisitionMode!=='collect') || (draft.forwardingTargets||draft.targets||[]).length>0 || (value?.sources||draft.sources||[]).some(source=>source.protocolId && source.protocolId!=='iec104'));
}
export const activeForwardingTargets=draft=>draft.acquisitionMode==='collect_and_forward'?draft.targets:[];
const validText=(s,max=128)=>typeof s==='string'&&s.length<=max&&!/\p{Cc}/u.test(s);
const validId=s=>typeof s==='string'&&/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(s);
const integerIn=(value,min,max)=>typeof value==='string'&&/^\d+$/.test(value)&&Number(value)>=min&&Number(value)<=max;
export function newProjectIssues(draft){
 const issues=[],add=(step,path,message,phase='draft')=>issues.push({step,path,message,phase});
 if(!validText(draft.name)||!draft.name.trim())add(0,'name','填写工程名称。');
 if(!validText(draft.stationName)||!draft.stationName.trim())add(0,'stationName','填写本工程所属站点。');
 if(!['collect','collect_and_forward'].includes(draft.acquisitionMode))add(0,'acquisitionMode','选择仅采集监控或采集监控＋转发。');
 if(!draft.sources.length)add(1,'sources','至少添加一个采集来源。');
 const names=new Set();
 for(const s of draft.sources){
  const base=`source.${s.id}`;
  if(!validText(s.name)||!s.name.trim())add(1,`${base}.name`,'填写采集来源名称。');
  else if(names.has(s.name.trim()))add(1,`${base}.name`,'采集来源名称重复，请区分装置或网关。');else names.add(s.name.trim());
  if(!acquisitionProtocols.some(p=>p.id===s.protocolId)){add(1,`${base}.protocolId`,`${s.name}：先选择采集协议，再导入所属点表。`);continue;}
  add(1,`${base}.nodeId`,`${s.name}：${s.nodeId?'原指定采集节点待部署核验':'采集节点待部署确认，单节点自动使用、多节点时再选择'}。`,'publish');
  const c=s.connections[s.protocolId];
  if(s.protocolId==='other'){
   if(!c.name.trim())add(1,`${base}.protocolName`,`${s.name}：填写其他协议的名称。`);
   add(1,`${base}.protocolId`,`${s.name}：接入能力及连接参数待核对。`,'publish');
  }else{
   if(!c.host)add(1,`${base}.host`,`${s.name}：发布前填写装置 IP 或主机名。`,'publish');
   else if(!reviewHostValid(c.host))add(1,`${base}.host`,`${s.name}：装置地址格式无效，请将端口单独填写。`);
   if(!integerIn(c.port,1,65535))add(1,`${base}.port`,`${s.name}：端口应为 1～65535。`,c.port?'draft':'publish');
   if(s.protocolId==='iec104'&&!integerIn(c.commonAddress,1,65535))add(1,`${base}.commonAddress`,`${s.name}：公共地址应为 1～65535。`,c.commonAddress?'draft':'publish');
   if(s.protocolId==='modbus-tcp'&&!integerIn(c.unitId,0,255))add(1,`${base}.unitId`,`${s.name}：单元标识应为 0～255。`,c.unitId?'draft':'publish');
   if(s.protocolId!=='iec104')add(1,`${base}.protocolId`,`${s.name}：该协议的自动组态链路待接入。`,'publish');
  }
  if(!s.files.length)add(2,`${base}.files`,`${s.name}：选择点表文件。`,'generate');
  else if(s.files.some(f=>f.needsReselect))add(2,`${base}.files`,`${s.name}：重新选择上次登记的点表文件。`,'generate');
 }
 if(draft.drawings.some(f=>f.needsReselect))add(2,'drawings','重新选择上次登记的图纸，才能生成对应位置图。','generate');
 if(draft.acquisitionMode==='collect_and_forward'){
  if(!draft.targets.length)add(1,'targets','发布前补充上送目标及地址映射。','publish');
  for(const t of draft.targets){
   const base=`target.${t.id}`,c=t.connections[t.protocolId];
   if(!t.name.trim())add(1,`${base}.name`,'填写上送目标名称。');
   if(!forwardingProtocols.some(p=>p.id===t.protocolId)){add(1,`${base}.protocolId`,`${t.name}：选择上送协议。`,'publish');continue;}
   add(1,`${base}.nodeId`,`${t.name}：${t.nodeId?'原指定执行节点待部署核验':'执行节点待部署确认，单节点自动使用、多节点时再选择'}。`,'publish');
   if(!c.host)add(1,`${base}.host`,`${t.name}：填写${t.protocolId==='udp-sender'?'目标':'本机监听'}地址。`,'publish');
   else if(!reviewHostValid(c.host))add(1,`${base}.host`,`${t.name}：地址格式无效。`);
   if(!integerIn(c.port,1,65535))add(1,`${base}.port`,`${t.name}：端口应为 1～65535。`,c.port?'draft':'publish');
   if(t.protocolId==='iec104-server'&&!integerIn(c.commonAddress,1,65535))add(1,`${base}.commonAddress`,`${t.name}：公共地址应为 1～65535。`,c.commonAddress?'draft':'publish');
   if(t.sendPolicy==='periodic'&&!integerIn(t.periodSeconds,1,86400))add(1,`${base}.periodSeconds`,`${t.name}：周期应为 1～86400 秒。`);
   add(2,`${base}.mapping`,`${t.name}：设备识别后检查转发选点、输出地址及质量/时标兼容性。`,'publish');
  }
 }
 return issues;
}
export function reviewFileMetadata(file,drawing=false){
 const format=String(file.name).split('.').pop().toLowerCase(),limit=drawing?128*1024*1024:2*1024*1024;
 if(!validText(file.name,256)||!file.name.trim()||!(drawing?['pdf','dwg','dxf']:['csv','tsv','xls','xlsx','txt']).includes(format))throw Error(drawing?'图纸请选择 PDF、DWG 或 DXF。':'点表请选择 CSV、TSV、XLS、XLSX 或分隔文本 TXT。');
 if(!Number.isSafeInteger(file.size)||file.size<1||file.size>limit)throw Error(drawing?'评审图纸单份限 128 MiB。':'点表须为 1 字节至 2 MiB。');
 return {id:id('file'),name:file.name,format,size:file.size,needsReselect:false,...(!drawing?{sheetName:'',headerRow:1,autoRecognize:true,mapping:{}}:{})};
}
export function mergeReviewFiles(previous,incoming){
 const result=previous.map(file=>({...file}));
 for(const file of incoming){const index=result.findIndex(old=>old.needsReselect&&old.name===file.name&&old.format===file.format);if(index>=0)result[index]={...file,id:result[index].id};else result.push({...file});}
 return result;
}
export function serializeNewProject(draft){
 const copy=structuredClone(draft);
 for(const f of [...copy.drawings,...copy.sources.flatMap(s=>s.files)])f.needsReselect=true;
 return JSON.stringify(copy);
}
export function restoreNewProject(raw){
 try{
  if(typeof raw!=='string'||raw.length>256*1024)return null;
  const d=JSON.parse(raw);
  if(d.reviewSchemaVersion!==1||d.businessType!=='auxiliary'||!validText(d.name)||!validText(d.stationName)||!['','collect','collect_and_forward'].includes(d.acquisitionMode)||!Array.isArray(d.sources)||!d.sources.length||d.sources.length>16||!Array.isArray(d.targets)||d.targets.length>8||!Array.isArray(d.drawings)||d.drawings.length>8)return null;
  const fileValid=(f,drawing=false)=>f&&validId(f.id)&&validText(f.name,256)&&f.name.trim()&&Number.isSafeInteger(f.size)&&f.size>0&&f.size<=(drawing?128*1024*1024:2*1024*1024)&&(drawing?['pdf','dwg','dxf']:['csv','tsv','xls','xlsx','txt']).includes(f.format)&&(drawing||((f.sheetName===undefined||validText(f.sheetName,128))&&(f.headerRow===undefined||Number.isInteger(f.headerRow)&&f.headerRow>=1&&f.headerRow<=1000)&&(f.autoRecognize===undefined||typeof f.autoRecognize==='boolean')&&(f.mapping===undefined||f.mapping&&typeof f.mapping==='object'&&!Array.isArray(f.mapping)&&Object.keys(f.mapping).every(k=>['sourcePointId','name','type','ioa','typeId','unit','equipmentCode','equipmentName','category','propertyCode','stationCode','stationName','remoteAddress','port','commonAddress','nodeId'].includes(k)&&Number.isInteger(f.mapping[k])&&f.mapping[k]>=-1&&f.mapping[k]<1024))));
  const connectionsValid=(value,defaults)=>value&&Object.keys(defaults).every(k=>typeof value[k]==='string'&&value[k].length<=2048)&&Object.keys(value).every(k=>Object.hasOwn(defaults,k));
  if(new Set(d.sources.map(s=>s.id)).size!==d.sources.length||new Set(d.targets.map(t=>t.id)).size!==d.targets.length)return null;
  for(const s of d.sources){
   if(!validId(s.id)||!validText(s.name)||!validText(s.nodeId,64)||!validText(s.matchKey)||!['',...acquisitionProtocols.map(p=>p.id)].includes(s.protocolId)||!Array.isArray(s.files)||s.files.length>32||!s.files.every(f=>fileValid(f))||typeof s.addressingNote!=='string'||s.addressingNote.length>2048||typeof s.encodingNote!=='string'||s.encodingNote.length>2048)return null;
   for(const protocol of acquisitionProtocols)if(!connectionsValid(s.connections?.[protocol.id],newAcquisitionSource().connections[protocol.id]))return null;
  }
  for(const t of d.targets){if(!validId(t.id)||!validText(t.name)||!validText(t.nodeId,64)||!['',...forwardingProtocols.map(p=>p.id)].includes(t.protocolId)||!['onChange','periodic','everyUpdate'].includes(t.sendPolicy)||typeof t.periodSeconds!=='string'||!['after_recognition','preserve_if_unique'].includes(t.addressPolicy))return null;
   for(const p of forwardingProtocols)if(!connectionsValid(t.connections?.[p.id],newForwardingTarget().connections[p.id]))return null;}
  if(!d.drawings.every(f=>fileValid(f,true))||d.sources.reduce((n,s)=>n+s.files.length,0)>32)return null;
  // Only metadata is retained. No restored file is described as selected or parsed.
  for(const f of [...d.drawings,...d.sources.flatMap(s=>s.files)])f.needsReselect=true;
  return d;
 }catch{return null;}
}
