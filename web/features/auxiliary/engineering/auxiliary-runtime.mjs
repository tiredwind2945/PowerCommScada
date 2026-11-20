export const auxiliaryMappingLimits = Object.freeze({rows:40000,bytes:8*1024*1024});
// Addresses are supplied explicitly. Manufacturer row numbers never become IOAs.
export function runtimeRows(records,directory,previous=[],makeId=prefix=>prefix+'-'+crypto.randomUUID()){
 const slots=new Map(directory.equipment.flatMap(e=>e.slots.map(s=>[s.slotId,{equipment:e,slot:s}]))),old=new Map(previous.map(m=>[m.slotId,m]));
 return records.filter(r=>r.disposition==='input_slot').map(r=>{
  const prior=old.get(r.slotId)||previous.find(m=>m.fileId===r.fileId&&m.sourceSheet===r.sheet&&m.sourceRow===r.row&&m.channelId===r.channelId),actual=slots.get(prior?.slotId||r.slotId);if(!actual||actual.equipment.equipmentId!==(prior?.equipmentId||r.equipmentId))throw Error('设备结构与资料记录不一致，请先重新核对结构。');
  return {name:actual.equipment.name+' / '+actual.slot.name,mapping:prior?{...prior}:{equipmentId:r.equipmentId,slotId:r.slotId,pointId:makeId('point'),inputBindingId:makeId('input'),equipmentBindingId:makeId('binding'),channelId:r.channelId,fileId:r.fileId,sourceKey:r.recordId,sourceSheet:r.sheet,sourceRow:r.row,ioa:null,typeId:null,unit:actual.slot.unit||''}};
 });
}
// Only explicit, unambiguous columns are candidates. Neither row numbers nor
// inferred names are used as protocol addresses or types. Existing mappings
// remain authoritative until the user edits them.
export function suggestRuntimeMappings(rows,records,files,sources,previous=[]){
 const recordsById=new Map(records.map(r=>[r.recordId,r]));
 const fileInputs=new Map(sources.flatMap(source=>source.files.map(file=>[`${source.channelId}\0${file.fileId}`,file])));
 const labels={ioa:new Set(['ioa','信息体地址','点地址']),typeId:new Set(['typeid','asdu类型','类型标识','类型标识号']),unit:new Set(['unit','单位'])};
 const columns=(evidence,input,key)=>{
  const selected=input?.mapping?.[key];
  if(Number.isInteger(selected))return selected>=0&&(evidence.headers||[]).some(h=>h.index===selected)?selected:null;
  const matches=(evidence.headers||[]).filter(h=>labels[key].has(String(h.name).replace(/\s+/gu,'').toLowerCase()));
  return matches.length===1?matches[0].index:null;
 };
 return rows.map(row=>{
  const m=row.mapping;if(previous.some(p=>p.slotId===m.slotId||(p.fileId===m.fileId&&p.channelId===m.channelId&&p.sourceSheet===m.sourceSheet&&p.sourceRow===m.sourceRow)))return row;
  const r=recordsById.get(m.sourceKey);
  if(!r||r.channelId!==m.channelId||r.fileId!==m.fileId||r.sheet!==m.sourceSheet||r.row!==m.sourceRow||!Array.isArray(r.cells))return row;
  const matching=files.filter(f=>f.channelId===m.channelId&&f.fileId===m.fileId&&f.sheetName===m.sourceSheet);
  if(matching.length!==1)return row;
  const f=matching[0],input=fileInputs.get(`${m.channelId}\0${m.fileId}`),read=key=>{const column=columns(f,input,key);return column===null?'':String(r.cells[column]??'').trim();};
  const address=read('ioa'),type=read('typeId'),unit=read('unit');
  const ioa=/^(0|[1-9][0-9]{0,7})$/.test(address)&&Number(address)<=16777215?Number(address):null;
  const typeId=['1','3','13','30','31','36'].includes(type)?Number(type):null;
  return {...row,mapping:{...m,ioa:m.ioa??ioa,typeId:m.typeId??typeId,unit:m.unit||((unit.length<=64)?unit:'')}};
 });
}
export function runtimeMappingsHaveDuplicateAddresses(rows){
 const seen=new Set();for(const {mapping:m} of rows){if(!Number.isInteger(m.ioa))continue;const key=m.channelId+':'+m.ioa;if(seen.has(key))return true;seen.add(key);}return false;
}
const header=['测点编码','测点名称','信息体地址','ASDU类型','单位'];
const quote=value=>'"'+String(value??'').replaceAll('"','""')+'"';
export function runtimeCsv(rows){return '\uFEFF'+[header,...rows.map(r=>[r.mapping.slotId,r.name,r.mapping.ioa,r.mapping.typeId,r.mapping.unit])].map(r=>r.map(quote).join(',')).join('\r\n')+'\r\n';}
function parseCsv(text){
 if(typeof text!=='string'||new TextEncoder().encode(text).length>auxiliaryMappingLimits.bytes)throw Error('地址映射文件须为 UTF-8 CSV，且不超过 8 MiB。');
 const lines=[],row=[];let cell='',quoted=false,closed=false;text=text.replace(/^\uFEFF/,'');
 for(let i=0;i<=text.length;i++){
  const c=text[i];if(quoted){if(c==='"'){if(text[i+1]==='"'){cell+='"';i++;}else{quoted=false;closed=true;}}else if(c===undefined)throw Error('CSV 引号未闭合。');else cell+=c;continue;}
  if(c==='"'&&!cell&&!closed){quoted=true;continue;}
  if(c===','||c==='\n'||c==='\r'||c===undefined){row.push(cell);cell='';closed=false;if(row.length>5)throw Error('CSV 必须保留模板中的 5 列。');if(c!==','){if(row.some(Boolean))lines.push([...row]);row.length=0;if(c==='\r'&&text[i+1]==='\n')i++;if(lines.length>auxiliaryMappingLimits.rows+1)throw Error('地址映射最多 40000 行。');}continue;}
  if(closed)throw Error('CSV 引号后存在多余字符。');cell+=c;if(cell.length>1024)throw Error('CSV 单元格过长。');
 }return lines;
}
export function importRuntimeCsv(text,rows){
 const [labels,...values]=parseCsv(text);if(!labels||labels.join('|')!==header.join('|'))throw Error('CSV 表头与地址映射模板不一致。');
 const bySlot=new Map(rows.map(r=>[r.mapping.slotId,r])),seen=new Set(),addresses=new Set();
 const mapped=values.map((v,i)=>{
  if(v.length!==5||!bySlot.has(v[0])||seen.has(v[0]))throw Error(`第 ${i+2} 行测点编码不存在或重复。`);seen.add(v[0]);
  if(!/^(0|[1-9][0-9]{0,7})$/.test(v[2])||Number(v[2])>16777215||!['1','3','13','30','31','36'].includes(v[3])||v[4].length>64)throw Error(`第 ${i+2} 行 IOA、ASDU 类型或单位无效。`);
  const old=bySlot.get(v[0]),address=old.mapping.channelId+':'+v[2];if(addresses.has(address))throw Error(`第 ${i+2} 行通道内 IOA 重复。`);addresses.add(address);
  return {...old,mapping:{...old.mapping,ioa:Number(v[2]),typeId:Number(v[3]),unit:v[4]}};
 });
 if(mapped.length!==rows.length)throw Error(`需要覆盖全部 ${rows.length} 个监测点，当前提供 ${mapped.length} 行。`);
 return mapped;
}
