import {emptySetup,newSource,readSetupFile} from './../../project/setup-client.mjs';
import {newAuxiliaryProject,newAcquisitionSource,newForwardingTarget,activeForwardingTargets,auxiliaryQuickSetupUnsupported} from './new-project-model.mjs';

export function draftFromAuxiliarySetup(summary,projectName=''){
 const draft=newAuxiliaryProject();draft.name=projectName;draft.stationName=summary?.stationInfo?.name||summary?.auxiliaryDraft?.stationName||'';draft.acquisitionMode=summary?.auxiliaryDraft?.acquisitionMode||'collect';
 if(!summary)return draft;
 const metadata=f=>({id:f.fileId,name:f.name,format:f.format,size:f.size,needsReselect:false,sheetName:f.sheetName||'',headerRow:f.headerRow||1,autoRecognize:f.autoRecognize??true,mapping:{...(f.mapping||{})}});
 draft.sources=summary.sources.map((s,i)=>{const source=newAcquisitionSource(i+1),c=source.connections[s.protocolId];source.id=s.channelId;source.name=s.name;source.protocolId=s.protocolId;source.nodeId=s.nodeId;Object.assign(source,{matchKey:s.importHints?.matchKey||'',addressingNote:s.importHints?.addressingNote||'',encodingNote:s.importHints?.encodingNote||''});
  if(c){Object.assign(c,{host:s.remoteAddress,port:s.port?String(s.port):c.port});if(s.protocolId==='iec104')Object.assign(c,{commonAddress:s.commonAddress?String(s.commonAddress):'',timeZone:s.stationTimeZone});
   if(s.protocolId==='modbus-tcp')Object.assign(c,{unitId:s.protocolOptions?.unitId||'',byteOrder:s.protocolOptions?.byteOrder||''});
   if(s.protocolId==='iec61850')c.iedName=s.protocolOptions?.iedName||'';
   if(s.protocolId==='other')Object.assign(c,{name:s.protocolOptions?.protocolName||'',description:s.protocolOptions?.description||''});}
  source.files=s.files.map(metadata);return source;});
 draft.drawings=summary.drawings.map(metadata);
 draft.targets=(summary.auxiliaryDraft?.forwardingTargets||[]).map((t,i)=>{const target=newForwardingTarget(i+1);Object.assign(target,{id:t.targetId,name:t.name,protocolId:t.protocolId,nodeId:t.nodeId,sendPolicy:t.sendPolicy,periodSeconds:String(t.periodSeconds),addressPolicy:t.addressPolicy});
  const c=target.connections[t.protocolId];if(c)Object.assign(c,{host:t.host,port:t.port?String(t.port):'',...(t.protocolId==='iec104-server'?{commonAddress:t.commonAddress?String(t.commonAddress):''}:{})});return target;});
 return draft;
}

export async function prepareAuxiliaryInput({projectId,draft,rawFiles,summary,identitySeed,nodeIds=[],readFile=readSetupFile}){
 if(auxiliaryQuickSetupUnsupported(summary)||auxiliaryQuickSetupUnsupported(draft))throw Error('此工程包含非 IEC104 采集或转发配置，快捷设置无法修改；请从工程资料继续处理，原配置已保留。');
 const {generatedTemplateVersion,generated,...savedSetup}=summary||{};
 const input={...emptySetup(projectId),...structuredClone(savedSetup),sources:[],drawings:[]},existing=new Map([...(summary?.drawings||[]),...(summary?.sources||[]).flatMap(s=>s.files)].map(f=>[f.fileId,f]));
 let pdfBytes=0,otherBytes=0;
 async function file(meta,drawing){
  if(drawing&&meta.format==='pdf')pdfBytes+=meta.size;else otherBytes+=meta.size;
  if(pdfBytes>128*1024*1024||otherBytes>8*1024*1024)throw Error('全部 PDF 合计限 128 MiB，其他原件合计限 8 MiB。');
  const raw=rawFiles.get(meta.id);
  if(raw){const parsed=await readFile(raw,drawing,meta.id);const saved=existing.get(meta.id);const base=saved?.sha256===parsed.sha256?{...saved}:{...parsed,fileId:meta.id};return drawing?base:{...base,sheetName:meta.sheetName||'',headerRow:meta.headerRow||1,autoRecognize:meta.autoRecognize??true,mapping:{...(meta.mapping||{})}};}
  const saved=existing.get(meta.id);if(!saved||saved.name!==meta.name||saved.format!==meta.format||saved.size!==meta.size||meta.needsReselect)throw Error(`请重新选择 ${meta.name}。`);
  return drawing?{...saved}:{...saved,sheetName:meta.sheetName||'',headerRow:meta.headerRow||1,autoRecognize:meta.autoRecognize??true,mapping:{...(meta.mapping||{})}};
 }
 for(const source of draft.sources){
  if(!source.protocolId)throw Error('请先明确每个来源的采集协议。');
  const c=source.connections[source.protocolId],s={...newSource(),...summary?.sources.find(item=>item.channelId===source.id),channelId:source.id,name:source.name,protocolId:source.protocolId,nodeId:source.nodeId|| (nodeIds.length===1?nodeIds[0]:''),remoteAddress:c.host||'',port:Number(c.port)||0,commonAddress:Number(c.commonAddress)||0,stationTimeZone:c.timeZone||'Asia/Shanghai',stationName:draft.stationName};
  if(source.protocolId==='other')s.protocolOptions={protocolName:c.name,description:c.description};
  if(source.protocolId==='modbus-tcp')s.protocolOptions={unitId:c.unitId,byteOrder:c.byteOrder};
  if(source.protocolId==='iec61850')s.protocolOptions={iedName:c.iedName};
  s.importHints={matchKey:source.matchKey,addressingNote:source.addressingNote,encodingNote:source.encodingNote};
  s.files=[];for(const meta of source.files)s.files.push(await file(meta,false));input.sources.push(s);
 }
 for(const meta of draft.drawings)input.drawings.push(await file(meta,true));
 const targets=activeForwardingTargets(draft).map(t=>{const c=t.connections[t.protocolId]||{};return {targetId:t.id,name:t.name,protocolId:t.protocolId,nodeId:t.nodeId||(nodeIds.length===1?nodeIds[0]:''),host:c.host||'',port:Number(c.port)||0,commonAddress:Number(c.commonAddress)||0,sendPolicy:t.sendPolicy,periodSeconds:Number(t.periodSeconds)||10,addressPolicy:t.addressPolicy};});
 input.auxiliaryDraft={schemaVersion:1,identitySeed,stationName:draft.stationName,acquisitionMode:draft.acquisitionMode,forwardingTargets:targets,...(summary?.auxiliaryDraft?.runtime?{runtime:structuredClone(summary.auxiliaryDraft.runtime)}:{})};
 if(input.auxiliaryDraft.runtime&&input.sources.some((s,i)=>['nodeId','remoteAddress','port','commonAddress','stationTimeZone'].some(k=>s[k]!==summary.sources[i]?.[k])))input.auxiliaryDraft.runtime.confirmed=false;
 return input;
}
